// Output on CoreAudio: an AUHAL unit whose render callback runs the same realtime path as PipeWire's process().
// Control calls hold ctl_; the realtime thread never locks and hands what PipeWire's loop thread did (stopping after
// the pause ramp, gapless transitions, the drain) to events_. A stopped unit runs no callback, which stands in for
// PipeWire's "not streaming" whenever RT-owned state is touched from the control side.
//
// Exclusive mode (hog mode) is not implemented: asking for it plays shared and reports the fallback.
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

#include "audio/output.hpp"
#include "audio/output_dsp.hpp"
#include "audio/tempo.hpp"
#include "core/log.hpp"
#include "mac/coreaudio.h"

namespace lyren::audio {

    namespace {
        constexpr uint32_t max_channels = 16;
    } // namespace

    Output::Output(std::atomic<uint32_t> &wake, Events events)
    : wake_(wake),
      ev_(std::move(events)) {
        refresh_devices();
        lymac_audio_watch(
            [](void *self) {
                auto *o = static_cast<Output *>(self);
                o->refresh_devices();
                if (o->ev_.devices_changed) {
                    o->ev_.devices_changed();
                }
                o->post_rt(rt_devices);
            },
            this);
        events_ = std::jthread([this](std::stop_token stop) {
            run_events(stop);
        });
    }

    Output::~Output() {
        lymac_audio_watch(nullptr, nullptr);
        events_.request_stop();
        post_rt(rt_quit);
        events_.join();
        std::lock_guard lk(ctl_);
        destroy_stream_locked();
    }

    void Output::refresh_devices() {
        std::array<lymac_audio_device, 32> list;
        const int n = lymac_audio_devices(list.data(), static_cast<int>(list.size()));
        std::vector<AudioDevice> devs;
        for (int i = 0; i < n; ++i) {
            devs.push_back({.id = list[i].id, .name = list[i].uid, .description = list[i].name});
        }
        std::ranges::sort(devs, [](const AudioDevice &a, const AudioDevice &b) {
            return std::tie(a.description, a.name) < std::tie(b.description, b.name);
        });
        std::lock_guard lk(devices_mutex_);
        devices_ = std::move(devs);
    }

    void Output::run_events(std::stop_token stop) {
        while (!stop.stop_requested()) {
            rt_events_.wait(0, std::memory_order_acquire);
            const uint32_t ev = rt_events_.exchange(0, std::memory_order_acq_rel);
            if (ev & rt_quit) {
                continue;
            }
            if (ev & rt_transition) {
                std::lock_guard lk(ctl_);
                const uint64_t gen = rt_transition_gen_.load(std::memory_order_acquire);
                if (stream_ && rt_transition_session_.load(std::memory_order_acquire) == session_id_.load(std::memory_order_acquire)) {
                    generation_ = gen;
                    if (ev_.transitioned) {
                        ev_.transitioned(gen);
                    }
                }
            }
            if (ev & rt_deactivate) {
                std::lock_guard lk(ctl_);
                if (stream_ && !active_.load(std::memory_order_acquire) && pause_ramp_.load(std::memory_order_acquire)) {
                    suspend_stream_locked();
                }
            }
            if (ev & rt_devices) {
                // Follow the default output, or leave a device that went away and return once it is back.
                std::lock_guard lk(ctl_);
                if (stream_ && !lymac_audio_on_device(stream_, target_device_.c_str())) {
                    reconnect_stream_locked();
                }
            }
            if (ev & rt_drain) {
                // The last frame still has to travel through the device.
                const uint32_t rate = device_rate_.load(std::memory_order_relaxed);
                if (rate > 0) {
                    std::this_thread::sleep_for(std::chrono::microseconds(uint64_t{latency_frames_.load(std::memory_order_relaxed)} * 1'000'000 / rate));
                }
                std::lock_guard lk(ctl_);
                if (drained_state_.load(std::memory_order_acquire) && !drain_delivered_.exchange(true, std::memory_order_acq_rel) && ev_.drained) {
                    ev_.drained(drain_sequence_.load(std::memory_order_acquire));
                }
            }
        }
    }

    void Output::destroy_stream_locked() {
        ++stream_id_;
        active_stream_id_.store(stream_id_, std::memory_order_release);
        if (stream_) {
            lymac_audio_free(stream_);
            stream_ = nullptr;
        }
        running_ = false;
    }

    void Output::update_exclusive_state_locked() {
        exclusive_state_.store(exclusive_ ? ExclusiveState::fallback : ExclusiveState::off, std::memory_order_release);
    }

    void Output::suspend_stream_locked() {
        pause_ramp_.store(false, std::memory_order_release);
        stream_active_.store(false, std::memory_order_release);
        if (stream_) {
            lymac_audio_stop(stream_);
        }
        running_ = false;
        invalidate_timing();
        if (const uint32_t s = flush_seq_.load(std::memory_order_acquire); s != flush_applied_.load(std::memory_order_acquire)) {
            apply_flush_state(s);
            wake_if_waiting();
        }
    }

    void Output::fail_stream_locked(std::string err) {
        stream_error_.store(true, std::memory_order_release);
        wake_.fetch_add(1, std::memory_order_release);
        wake_.notify_one();
        if (ev_.error) {
            ev_.error(generation_, std::move(err));
        }
    }

    Result<void> Output::create_stream_locked(bool) {
        std::array<char, 256> err{};
        stream_ = lymac_audio_new(
            target_device_.c_str(), fmt_.rate, fmt_.channels, rate_passthrough_ || exclusive_,
            [](void *self, float *out, uint32_t frames) {
                static_cast<Output *>(self)->process(out, frames);
            },
            this, err.data(), err.size());
        update_exclusive_state_locked();
        if (!stream_) {
            return std::unexpected(std::string(err.data()));
        }
        device_rate_.store(static_cast<uint32_t>(lymac_audio_device_rate(stream_)), std::memory_order_relaxed);
        latency_frames_.store(lymac_audio_latency_frames(stream_), std::memory_order_relaxed);
        if (exclusive_ && ev_.exclusive_fallback) {
            ev_.exclusive_fallback(generation_);
        }
        volume_ready_.store(true, std::memory_order_release);
        const bool want_active = active_.load(std::memory_order_acquire);
        stream_active_.store(want_active, std::memory_order_release);
        if (want_active) {
            running_ = lymac_audio_start(stream_) != 0;
        }
        log::debug("coreaudio stream: {} Hz, {} ch{} (device {} Hz, {} frames latency)", fmt_.rate, fmt_.channels, target_device_.empty() ? "" : " -> " + target_device_,
                   device_rate_.load(), latency_frames_.load());
        return {};
    }

    void Output::reconnect_stream_locked(bool) {
        if (!stream_) {
            return;
        }
        destroy_stream_locked();
        stream_active_.store(false, std::memory_order_release);
        pause_ramp_.store(false, std::memory_order_release);
        invalidate_timing();
        ramp_.value = 0.f;
        std::ranges::fill(last_frame_, 0.f);
        eq_.reset();
        if (draining_ && !drain_delivered_.load(std::memory_order_acquire)) {
            draining_ = false;
            drained_state_.store(false, std::memory_order_release);
        }
        if (auto r = create_stream_locked(); !r) {
            log::warn("coreaudio reconnect failed: {}", r.error());
            fail_stream_locked(std::move(r.error()));
        }
    }

    void Output::release() {
        std::lock_guard lk(ctl_);
        session_id_.fetch_add(1, std::memory_order_acq_rel);
        destroy_stream_locked();
        stream_active_.store(false, std::memory_order_release);
        pause_ramp_.store(false, std::memory_order_release);
        volume_ready_.store(false, std::memory_order_release);
        update_exclusive_state_locked();
        invalidate_timing();
        ring_.reset();
        cap_ = 0;
        fmt_ = {};
        last_frame_.clear();
        last_frame_.shrink_to_fit();
        w_ = 0, r_ = 0, drop_to_ = 0, flush_base_ = 0, floor_base_ = 0, played_fp_ = 0, eos_ = UINT64_MAX;
        boundary_write_ = 0, boundary_read_ = 0;
        cancel_boundary_gen_ = 0, cancel_boundary_seq_ = 0;
        draining_ = false, drained_state_ = false, drain_delivered_ = false;
        pending_boundary_drain_ = false, pending_boundary_drain_seq_ = 0, flush_fading_ = false;
        publish({});
    }

    Result<void> Output::start(Format f, uint64_t generation) {
        if (f.channels > max_channels) {
            return std::unexpected("This audio file has more channels than the output supports");
        }
        {
            std::lock_guard lk(ctl_);
            if (stream_ && !stream_error_.load(std::memory_order_acquire) && f == fmt_) {
                generation_ = generation;
                ++stream_id_;
                active_stream_id_.store(stream_id_, std::memory_order_release);
                session_id_.fetch_add(1, std::memory_order_acq_rel);
            } else {
                session_id_.fetch_add(1, std::memory_order_acq_rel);
                destroy_stream_locked();
                stream_error_.store(false, std::memory_order_release);
                generation_ = generation;
                fmt_ = f;
                volume_ready_ = false;
                cap_ = f.rate;
                ring_ = std::make_unique_for_overwrite<float[]>(cap_ * f.channels);
                last_frame_.assign(f.channels, 0.f);
                w_ = 0, r_ = 0, drop_to_ = 0, flush_base_ = 0, floor_base_ = 0, played_fp_ = 0, eos_ = UINT64_MAX;
                boundary_write_ = 0, boundary_read_ = 0;
                cancel_boundary_gen_ = 0, cancel_boundary_seq_ = 0;
                flush_seen_ = flush_seq_.load(), flush_applied_ = flush_seen_;
                draining_ = false;
                drained_state_ = false;
                drain_delivered_ = false;
                pending_boundary_drain_ = false;
                pending_boundary_drain_seq_ = 0;
                flush_fading_ = false;
                pause_ramp_ = false;
                ramp_.configure(f.rate, 10);
                ramp_.value = 0.f;
                eq_.prepare(f.rate, f.channels);
                eq_seen_ = UINT32_MAX;
                sync_eq();
                meter_.reset(f.rate);
                publish({});
                invalidate_timing();
                return create_stream_locked();
            }
        }
        flush(0);
        return {};
    }

    void Output::flush(uint64_t first_frame) {
        eos_.store(UINT64_MAX, std::memory_order_relaxed);
        session_id_.fetch_add(1, std::memory_order_acq_rel);
        drop_to_.store(w_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        flush_base_.store(first_frame, std::memory_order_relaxed);
        const uint32_t seq = flush_seq_.fetch_add(1, std::memory_order_release) + 1;
        std::lock_guard lk(ctl_);
        if (!running_) {
            // No callback runs: apply it here, and restart if playback wants sound.
            if (flush_applied_.load(std::memory_order_acquire) != seq) {
                apply_flush_state(seq);
                wake_if_waiting();
            }
            drained_state_.store(false, std::memory_order_release);
            if (stream_ && active_.load(std::memory_order_acquire)) {
                pause_ramp_.store(false, std::memory_order_release);
                stream_active_.store(true, std::memory_order_release);
                running_ = lymac_audio_start(stream_) != 0;
            }
        }
        // While running, the next callback applies the flush (at once when drained or silent, else after a fade).
    }

    void Output::set_active(bool on, bool immediate) {
        active_.store(on, std::memory_order_release);
        {
            std::lock_guard lk(ctl_);
            if (on) {
                pause_ramp_.store(false, std::memory_order_release);
                if (!stream_ && fmt_.rate > 0 && !stream_error_.load(std::memory_order_acquire)) {
                    if (auto r = create_stream_locked(); !r) {
                        log::warn("coreaudio stream start failed: {}", r.error());
                        fail_stream_locked(std::move(r.error()));
                    }
                } else if (stream_ && !running_) {
                    stream_active_.store(true, std::memory_order_release);
                    running_ = lymac_audio_start(stream_) != 0;
                }
            } else if (!stream_ || immediate || !running_ || drained_state_.load(std::memory_order_acquire)) {
                suspend_stream_locked();
            } else {
                // Keep the unit running for ~10 ms while process() fades the audio down to silence.
                pause_ramp_.store(true, std::memory_order_release);
            }
        }
        if (!on) {
            publish({});
        }
    }

    void Output::set_volume(float linear) {
        std::lock_guard lk(ctl_);
        volume_ = linear;
        apply_volume();
    }

    void Output::apply_volume() {
        stream_volume_.store(volume_, std::memory_order_relaxed);
    }

    void Output::set_output(std::string_view node_name, bool rate_passthrough, bool exclusive) {
        std::lock_guard lk(ctl_);
        const bool reconnect_needed = target_device_ != node_name || exclusive_ != exclusive || (rate_passthrough_ || exclusive_) != (rate_passthrough || exclusive);
        target_device_ = node_name;
        rate_passthrough_ = rate_passthrough;
        exclusive_ = exclusive;
        update_exclusive_state_locked();
        if (reconnect_needed && stream_ && !stream_error_.load(std::memory_order_acquire)) {
            reconnect_stream_locked();
        }
    }

    void Output::set_name(std::string name) {
        std::lock_guard lk(ctl_);
        name_ = std::move(name);
    }

    void Output::process(float *dst, uint64_t n) {
        [[maybe_unused]]
        const ScopedFtzDaz no_denormals;
        const size_t ch = fmt_.channels;
        const int64_t callback_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();

        auto advance_played = [&](uint64_t frames) {
            const float spd = speed_.load(std::memory_order_relaxed);
            const uint64_t delta_fp = spd == 1.f ? frames * played_scale
                                                 : static_cast<uint64_t>(std::llround(static_cast<double>(frames) * static_cast<double>(spd) * static_cast<double>(played_scale)));
            played_fp_.store(played_fp_.load(std::memory_order_relaxed) + delta_fp, std::memory_order_release);
            played_ns_.store(played_ns_.load(std::memory_order_relaxed) + frames * 1000000000 / fmt_.rate, std::memory_order_relaxed);
        };
        // The stream volume, after the meter has seen the audio (PipeWire applies it after process()).
        auto finish = [&] {
            const float v = stream_volume_.load(std::memory_order_relaxed);
            if (v != 1.f) {
                for (size_t i = 0; i < n * ch; ++i) {
                    dst[i] *= v;
                }
            }
        };

        sync_eq();

        auto copy_ring = [&](uint64_t r, uint64_t count, float *out, float g) {
            const float *ring = ring_.get();
            for (uint64_t done = 0; done < count;) {
                const size_t at = static_cast<size_t>((r + done) % cap_);
                const size_t run = std::min<size_t>(static_cast<size_t>(count - done), cap_ - at);
                const float *__restrict src = ring + at * ch;
                float *__restrict dst_p = out + done * ch;
                const size_t samples = run * ch;
                if (g == 1.f) {
                    std::memcpy(dst_p, src, samples * sizeof(float));
                } else {
                    for (size_t i = 0; i < samples; ++i) {
                        dst_p[i] = src[i] * g;
                    }
                }
                done += run;
            }
            if (count > 0) {
                std::memcpy(last_frame_.data(), out + (count - 1) * ch, ch * sizeof(float));
            }
        };

        if (const uint32_t s = flush_seq_.load(std::memory_order_acquire); s != flush_seen_) {
            if (ramp_.value <= 0.f || draining_ || !active_.load(std::memory_order_acquire)) {
                apply_flush_state(s);
            } else {
                flush_fading_ = true;
            }
        }

        uint64_t offset = 0;
        uint64_t audible_frames = 0;

        auto fade_out = [&](uint64_t limit) {
            const uint64_t r = r_.load(std::memory_order_relaxed);
            const size_t count = std::min<uint64_t>(n - offset, static_cast<uint64_t>(std::ceil(ramp_.value / ramp_.step)));
            const size_t available = limit > r ? std::min<uint64_t>(count, limit - r) : 0;
            float *out = dst + offset * ch;
            copy_ring(r, available, out, gain_.load(std::memory_order_relaxed));
            for (size_t i = available; i < count; ++i) {
                std::copy_n(last_frame_.data(), ch, out + i * ch);
            }
            eq_.process(out, count);
            const size_t faded = ramp_.fade_out(out, count, ch);
            clamp_pcm(out, faded * ch);
            offset += faded;
            const size_t consumed = std::min(faded, available);
            r_.store(r + consumed, std::memory_order_seq_cst);
            return consumed;
        };

        if (flush_fading_) {
            fade_out(drop_to_.load(std::memory_order_relaxed));
            if (ramp_.value <= 0.f) {
                apply_flush_state(flush_seq_.load(std::memory_order_acquire));
            }
        }

        if (pause_ramp_.load(std::memory_order_acquire) && !active_.load(std::memory_order_acquire)) {
            uint64_t limit = w_.load(std::memory_order_acquire);
            const auto br = boundary_read_.load(std::memory_order_relaxed);
            if (br != boundary_write_.load(std::memory_order_acquire)) {
                limit = std::min(limit, boundaries_[br % boundary_slots].pos);
            }
            advance_played(fade_out(limit));
            if (offset < n) {
                std::fill_n(dst + offset * ch, static_cast<size_t>(n - offset) * ch, 0.f);
            }
            publish({});
            finish();
            if (ramp_.value <= 0.f) {
                post_rt(rt_deactivate);
            }
            wake_if_waiting();
            return;
        }

        // Normal streaming with gapless boundary crossing and fade-in from 0 after start/resume/seek.
        while (offset < n && !flush_fading_ && !pending_boundary_drain_) {
            const uint64_t r = r_.load(std::memory_order_relaxed);
            const uint64_t w = w_.load(std::memory_order_acquire);
            uint64_t want = std::min<uint64_t>(n - offset, w - r);
            const uint32_t br = boundary_read_.load(std::memory_order_relaxed);
            const uint32_t bw = boundary_write_.load(std::memory_order_acquire);
            if (br != bw) {
                const Boundary bnd = boundaries_[br % boundary_slots];
                if (bnd.pos <= r) {
                    boundary_read_.store(br + 1, std::memory_order_seq_cst);
                    if (cancel_boundary_gen_.load(std::memory_order_seq_cst) == bnd.generation) {
                        pending_boundary_drain_ = true;
                        pending_boundary_drain_seq_ = cancel_boundary_seq_.load(std::memory_order_relaxed);
                        break;
                    }
                    gain_.store(bnd.gain, std::memory_order_relaxed);
                    floor_base_.store(0, std::memory_order_relaxed);
                    played_fp_.store(0, std::memory_order_release);
                    rt_transition_gen_.store(bnd.generation, std::memory_order_relaxed);
                    rt_transition_session_.store(session_id_.load(std::memory_order_acquire), std::memory_order_release);
                    post_rt(rt_transition);
                    continue;
                }
                want = std::min(want, bnd.pos - r);
            }
            if (want == 0) {
                break;
            }
            float *out = dst + offset * ch;
            copy_ring(r, want, out, gain_.load(std::memory_order_relaxed));
            eq_.process(out, static_cast<size_t>(want));
            ramp_.apply(out, static_cast<size_t>(want), ch, 1.f);
            clamp_pcm(out, static_cast<size_t>(want) * ch);
            r_.store(r + want, std::memory_order_seq_cst);
            advance_played(want);
            offset += want;
            audible_frames += want;
        }

        const uint64_t cur_r = r_.load(std::memory_order_relaxed);
        const bool at_eos = cur_r == eos_.load(std::memory_order_acquire);
        const uint64_t audible_end = offset;
        if (offset < n) {
            if (!pending_boundary_drain_ && !at_eos && ramp_.value > 0.f) {
                fade_out(cur_r);
            }
            if (offset < n) {
                std::fill_n(dst + offset * ch, static_cast<size_t>(n - offset) * ch, 0.f);
            }
        }
        publish(meter_.measure(dst + (audible_end - audible_frames) * ch, static_cast<size_t>(audible_frames), ch));
        finish();

        // In PipeWire's terms: this buffer is still buffered, and the device delay follows it.
        if (const uint32_t rate = device_rate_.load(std::memory_order_relaxed); rate > 0) {
            publish_timing({
                .epoch = timing_epoch_.load(std::memory_order_acquire),
                .steady_origin_ns = callback_ns,
                .delay = latency_frames_.load(std::memory_order_relaxed),
                .rate_num = 1,
                .rate_denom = rate,
                .queued = 0,
                .buffered = n,
                .size = n,
                .stream_rate = fmt_.rate,
                .valid = true,
            });
        }

        if (!draining_ && !drain_delivered_.load(std::memory_order_acquire) && (pending_boundary_drain_ || (offset < n && at_eos))) {
            draining_ = true;
            drained_state_.store(true, std::memory_order_release);
            drain_sequence_.store(pending_boundary_drain_ ? pending_boundary_drain_seq_ : eos_sequence_.load(std::memory_order_relaxed), std::memory_order_release);
            post_rt(rt_drain);
        }
        wake_if_waiting();
    }

} // namespace lyren::audio
