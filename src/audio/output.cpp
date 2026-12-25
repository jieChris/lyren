#include "audio/output.hpp"

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/props.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <tuple>

#include "audio/output_dsp.hpp"
#include "audio/tempo.hpp"
#include "core/log.hpp"

namespace lyren::audio {

    namespace {
        constexpr std::array<uint32_t, 18> wave_mask_channels{
            SPA_AUDIO_CHANNEL_FL,  SPA_AUDIO_CHANNEL_FR,  SPA_AUDIO_CHANNEL_FC,  SPA_AUDIO_CHANNEL_LFE, SPA_AUDIO_CHANNEL_RL,  SPA_AUDIO_CHANNEL_RR,
            SPA_AUDIO_CHANNEL_FLC, SPA_AUDIO_CHANNEL_FRC, SPA_AUDIO_CHANNEL_RC,  SPA_AUDIO_CHANNEL_SL,  SPA_AUDIO_CHANNEL_SR,  SPA_AUDIO_CHANNEL_TC,
            SPA_AUDIO_CHANNEL_TFL, SPA_AUDIO_CHANNEL_TFC, SPA_AUDIO_CHANNEL_TFR, SPA_AUDIO_CHANNEL_TRL, SPA_AUDIO_CHANNEL_TRC, SPA_AUDIO_CHANNEL_TRR,
        };

        struct PwLock {
            pw_thread_loop *loop;
            explicit PwLock(pw_thread_loop *l)
            : loop(l) {
                pw_thread_loop_lock(loop);
            }
            ~PwLock() {
                pw_thread_loop_unlock(loop);
            }
            PwLock(const PwLock &) = delete;
            PwLock &operator=(const PwLock &) = delete;
        };
    } // namespace

    // PipeWire's stream callbacks; all but process run on PipeWire's main thread with its lock held.
    struct StreamEvents {
        static Output *self(void *ud) {
            return static_cast<Output *>(ud);
        }

        // The volume control only exists once the format is negotiated; setting it earlier is silently dropped.
        static void state_changed(void *ud, pw_stream_state, pw_stream_state state, const char *err) {
            auto *o = self(ud);
            if (state == PW_STREAM_STATE_ERROR) {
                if (o->exclusive_phase_ == Output::ExclusivePhase::connecting && o->fallback_event_) {
                    log::info("pipewire exclusive stream rejected ({}), falling back to shared mode", err && *err ? err : "device busy");
                    o->fallback_stream_id_ = o->stream_id_;
                    pw_loop_signal_event(pw_thread_loop_get_loop(o->loop_), o->fallback_event_);
                    return;
                }
                o->fail_stream_locked(err && *err ? err : "PipeWire stream error");
                return;
            }
            if (state != PW_STREAM_STATE_PAUSED && state != PW_STREAM_STATE_STREAMING) {
                return;
            }
            if (state == PW_STREAM_STATE_STREAMING) {
                if (o->exclusive_phase_ == Output::ExclusivePhase::connecting) {
                    o->exclusive_phase_ = Output::ExclusivePhase::established;
                } else if (o->exclusive_phase_ == Output::ExclusivePhase::fallback_pending) {
                    o->exclusive_phase_ = Output::ExclusivePhase::fallback;
                    if (o->ev_.exclusive_fallback) {
                        o->ev_.exclusive_fallback(o->generation_);
                    }
                }
            }
            if (state == PW_STREAM_STATE_PAUSED) {
                // Once PipeWire enters PAUSED, RT process() is no longer executing, so any pending flush can complete safely.
                if (const uint32_t s = o->flush_seq_.load(std::memory_order_acquire); s != o->flush_applied_.load(std::memory_order_acquire)) {
                    o->apply_flush_state(s);
                    pw_stream_flush(o->stream_, false);
                    o->wake_if_waiting();
                }
            }
            o->apply_volume();
            o->volume_ready_.store(true, std::memory_order_release);
        }

        static void fallback_to_shared(void *ud, uint64_t) {
            auto *o = self(ud);
            if (!o->stream_ || o->fallback_stream_id_ != o->stream_id_ || o->exclusive_phase_ != Output::ExclusivePhase::connecting) {
                return;
            }
            o->reconnect_stream_locked(false);
        }

        static void control_info(void *ud, uint32_t id, const pw_stream_control *c) {
            auto *o = self(ud);
            if (id != SPA_PROP_channelVolumes || !c->n_values || !o->ev_.volume || !o->volume_ready_) {
                return;
            }
            // Our own changes echo back, late ones while a slider is dragged; only report the ones made elsewhere.
            float v = *std::max_element(c->values, c->values + c->n_values);
            if (std::abs(v - o->volume_) < 1e-3f || std::chrono::steady_clock::now() - o->volume_set_ < std::chrono::milliseconds(300)) {
                return;
            }
            o->volume_ = v;
            o->ev_.volume(v);
        }

        static void process(void *ud) {
            self(ud)->process();
        }

        static void drained(void *ud) {
            auto *o = self(ud);
            if (!o->drained_state_.load(std::memory_order_acquire) || o->drain_delivered_.exchange(true, std::memory_order_acq_rel)) {
                return;
            }
            if (o->ev_.drained) {
                o->ev_.drained(o->drain_sequence_.load(std::memory_order_acquire));
            }
        }

        struct DeactivateMsg {
            uint64_t stream_id = 0;
        };
        struct TransitionMsg {
            uint64_t session_id = 0;
            uint64_t generation = 0;
        };

        static int deactivate_stream(spa_loop *, bool, uint32_t, const void *data, size_t size, void *ud) {
            auto *o = self(ud);
            if (size != sizeof(DeactivateMsg)) {
                return 0;
            }
            DeactivateMsg msg{};
            std::memcpy(&msg, data, sizeof msg);
            if (o->stream_ && msg.stream_id == o->stream_id_ && !o->active_.load(std::memory_order_acquire) && o->pause_ramp_.load(std::memory_order_acquire)) {
                o->suspend_stream_locked();
            }
            return 0;
        }

        static int notify_transition(spa_loop *, bool, uint32_t, const void *data, size_t size, void *ud) {
            auto *o = self(ud);
            if (size != sizeof(TransitionMsg)) {
                return 0;
            }
            TransitionMsg msg{};
            std::memcpy(&msg, data, sizeof msg);
            if (!o->stream_ || msg.session_id != o->session_id_.load(std::memory_order_acquire)) {
                return 0;
            }
            o->generation_ = msg.generation;
            if (o->ev_.transitioned) {
                o->ev_.transitioned(msg.generation);
            }
            return 0;
        }

        static constexpr pw_stream_events events = {
            .version = PW_VERSION_STREAM_EVENTS,
            .state_changed = state_changed,
            .control_info = control_info,
            .process = process,
            .drained = drained,
        };
    };

    struct RegistryEvents {
        static Output *self(void *ud) {
            return static_cast<Output *>(ud);
        }

        static void global(void *ud, uint32_t id, uint32_t, const char *type, uint32_t, const spa_dict *props) {
            if (!type || std::string_view(type) != PW_TYPE_INTERFACE_Node || !props) {
                return;
            }
            const char *media_class = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
            if (!media_class || std::string_view(media_class) != "Audio/Sink") {
                return;
            }
            const char *node_name = spa_dict_lookup(props, PW_KEY_NODE_NAME);
            if (!node_name || !*node_name) {
                return;
            }
            const char *desc = spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION);
            const char *nick = spa_dict_lookup(props, PW_KEY_NODE_NICK);
            AudioDevice dev{
                .id = id,
                .name = node_name,
                .description = (desc && *desc)   ? desc
                               : (nick && *nick) ? nick
                                                 : node_name,
            };
            auto *o = self(ud);
            {
                std::lock_guard lk(o->devices_mutex_);
                auto it = std::ranges::find(o->devices_, id, &AudioDevice::id);
                if (it != o->devices_.end()) {
                    *it = std::move(dev);
                } else {
                    o->devices_.push_back(std::move(dev));
                }
                std::ranges::sort(o->devices_, [](const AudioDevice &a, const AudioDevice &b) {
                    return std::tie(a.description, a.name, a.id) < std::tie(b.description, b.name, b.id);
                });
            }
            if (o->ev_.devices_changed) {
                o->ev_.devices_changed();
            }
        }

        static void global_remove(void *ud, uint32_t id) {
            auto *o = self(ud);
            bool removed = false;
            {
                std::lock_guard lk(o->devices_mutex_);
                removed = std::erase_if(o->devices_, [id](const AudioDevice &d) {
                              return d.id == id;
                          }) > 0;
            }
            if (removed && o->ev_.devices_changed) {
                o->ev_.devices_changed();
            }
        }

        static constexpr pw_registry_events events = {
            .version = PW_VERSION_REGISTRY_EVENTS,
            .global = global,
            .global_remove = global_remove,
        };
    };

    bool Output::ensure_core_locked() {
        if (core_) {
            return true;
        }
        context_ = pw_context_new(pw_thread_loop_get_loop(loop_), nullptr, 0);
        if (!context_) {
            return false;
        }
        core_ = pw_context_connect(context_, nullptr, 0);
        if (!core_) {
            pw_context_destroy(context_);
            context_ = nullptr;
            return false;
        }
        registry_ = pw_core_get_registry(core_, PW_VERSION_REGISTRY, 0);
        if (registry_) {
            pw_registry_add_listener(registry_, &registry_listener_, &RegistryEvents::events, this);
        }
        return true;
    }

    void Output::disconnect_core_locked() {
        if (registry_) {
            spa_hook_remove(&registry_listener_);
            pw_proxy_destroy(reinterpret_cast<pw_proxy *>(registry_));
            registry_ = nullptr;
        }
        {
            std::lock_guard lk(devices_mutex_);
            devices_.clear();
        }
        if (core_) {
            pw_core_disconnect(core_);
            core_ = nullptr;
        }
        if (context_) {
            pw_context_destroy(context_);
            context_ = nullptr;
        }
    }

    void Output::destroy_stream_locked() {
        ++stream_id_;
        active_stream_id_.store(stream_id_, std::memory_order_release);
        if (stream_) {
            spa_hook_remove(&listener_);
            pw_stream_destroy(stream_);
            stream_ = nullptr;
        }
        exclusive_phase_ = ExclusivePhase::none;
    }

    void Output::update_exclusive_state_locked() {
        ExclusiveState st = ExclusiveState::off;
        if (exclusive_) {
            switch (exclusive_phase_) {
                case ExclusivePhase::none:
                    st = ExclusiveState::standby;
                    break;
                case ExclusivePhase::connecting:
                case ExclusivePhase::established:
                    st = ExclusiveState::active;
                    break;
                case ExclusivePhase::fallback_pending:
                case ExclusivePhase::fallback:
                    st = ExclusiveState::fallback;
                    break;
            }
        }
        exclusive_state_.store(st, std::memory_order_release);
    }

    void Output::teardown_stream_locked() {
        destroy_stream_locked();
        stream_active_.store(false, std::memory_order_release);
        pause_ramp_.store(false, std::memory_order_release);
        volume_ready_.store(false, std::memory_order_release);
        invalidate_timing();
        ramp_.value = 0.f;
        std::ranges::fill(last_frame_, 0.f);
        eq_.reset();
        // If the previous stream had started draining without yet delivering `drained`, let the recreated stream re-trigger it once.
        if (draining_ && !drain_delivered_.load(std::memory_order_acquire)) {
            draining_ = false;
            drained_state_.store(false, std::memory_order_release);
        }
    }

    void Output::suspend_stream_locked() {
        if (exclusive_) {
            teardown_stream_locked();
            if (const uint32_t s = flush_seq_.load(std::memory_order_acquire); s != flush_applied_.load(std::memory_order_acquire)) {
                apply_flush_state(s);
                wake_if_waiting();
            }
            update_exclusive_state_locked();
            return;
        }
        pause_ramp_.store(false, std::memory_order_release);
        stream_active_.store(false, std::memory_order_release);
        if (stream_) {
            pw_stream_set_active(stream_, false);
        }
        invalidate_timing();
    }

    void Output::fail_stream_locked(std::string err) {
        exclusive_phase_ = ExclusivePhase::none;
        update_exclusive_state_locked();
        stream_error_.store(true, std::memory_order_release);
        wake_.fetch_add(1, std::memory_order_release);
        wake_.notify_one();
        if (ev_.error) {
            ev_.error(generation_, std::move(err));
        }
    }

    Result<void> Output::create_stream_locked(bool allow_exclusive) {
        const bool match_rate = rate_passthrough_ || exclusive_;
        const bool want_exclusive = exclusive_ && allow_exclusive;
        const std::string latency = match_rate ? std::format("{}/{}", std::max<uint32_t>(1024, fmt_.rate / 24), fmt_.rate) : std::string("2048/48000");
        // state.restore-props/target=false keeps WirePlumber from restoring an old volume or mixer sink over ours.
        pw_properties *props = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback", PW_KEY_MEDIA_ROLE, "Music", PW_KEY_APP_NAME, "Lyren",
                                                 PW_KEY_APP_ICON_NAME, "lyren", PW_KEY_NODE_NAME, "lyren", PW_KEY_NODE_LATENCY, latency.c_str(), "state.restore-props", "false",
                                                 "state.restore-target", "false", PW_KEY_MEDIA_NAME, name_.c_str(), nullptr);
        if (!target_device_.empty()) {
            pw_properties_set(props, PW_KEY_TARGET_OBJECT, target_device_.c_str());
        }
        if (match_rate && fmt_.rate > 0) {
            const std::string rate_prop = std::format("1/{}", fmt_.rate);
            pw_properties_set(props, PW_KEY_NODE_RATE, rate_prop.c_str());
            pw_properties_set(props, PW_KEY_NODE_FORCE_RATE, "0");
        }
        stream_ = pw_stream_new(core_, "Lyren", props);
        if (!stream_) {
            exclusive_phase_ = ExclusivePhase::none;
            update_exclusive_state_locked();
            return std::unexpected("Could not create PipeWire audio stream");
        }
        pw_stream_add_listener(stream_, &listener_, &StreamEvents::events, this);
        alignas(SPA_POD_ALIGN) std::array<uint8_t, 1024> buf;
        spa_pod_builder b = SPA_POD_BUILDER_INIT(buf.data(), buf.size());
        spa_audio_info_raw info{.format = SPA_AUDIO_FORMAT_F32, .rate = fmt_.rate, .channels = fmt_.channels};
        if (fmt_.channels == 1 && fmt_.channel_mask == 0) {
            info.position[0] = SPA_AUDIO_CHANNEL_MONO;
        } else {
            const uint32_t mask = fmt_.channel_mask != 0 ? fmt_.channel_mask : canonical_channel_mask(fmt_.channels);
            constexpr uint32_t valid_bits = (1u << wave_mask_channels.size()) - 1u;
            if ((mask & ~valid_bits) == 0 && std::popcount(mask) == static_cast<int>(fmt_.channels)) {
                size_t idx = 0;
                for (size_t bit = 0; bit < wave_mask_channels.size(); ++bit) {
                    if ((mask & (1u << bit)) != 0) {
                        info.position[idx++] = wave_mask_channels[bit];
                    }
                }
            } else {
                info.flags = SPA_AUDIO_FLAG_UNPOSITIONED;
            }
        }
        std::array<const spa_pod *, 1> params = {spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &info)};
        auto flags = PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS;
        if (want_exclusive) {
            flags = flags | PW_STREAM_FLAG_EXCLUSIVE;
        }
        const bool want_active = active_.load(std::memory_order_acquire);
        stream_active_.store(want_active, std::memory_order_release);
        if (!want_active) {
            flags = flags | PW_STREAM_FLAG_INACTIVE;
        }
        exclusive_phase_ = want_exclusive ? ExclusivePhase::connecting : exclusive_ ? ExclusivePhase::fallback_pending : ExclusivePhase::none;
        if (pw_stream_connect(stream_, PW_DIRECTION_OUTPUT, PW_ID_ANY, pw_stream_flags(flags), params.data(), static_cast<uint32_t>(params.size())) < 0) {
            destroy_stream_locked();
            stream_active_.store(false, std::memory_order_release);
            if (want_exclusive) {
                return create_stream_locked(false);
            }
            update_exclusive_state_locked();
            return std::unexpected("Could not connect PipeWire audio stream");
        }
        update_exclusive_state_locked();
        log::debug("pipewire stream: {} Hz, {} ch{}{}{}", fmt_.rate, fmt_.channels, target_device_.empty() ? "" : " -> " + target_device_, match_rate ? " (rate passthrough)" : "",
                   want_exclusive ? " (exclusive)" : "");
        return {};
    }

    void Output::reconnect_stream_locked(bool allow_exclusive) {
        if (!stream_) {
            return;
        }
        teardown_stream_locked();
        if (auto r = create_stream_locked(allow_exclusive); !r) {
            log::warn("pipewire reconnect failed: {}", r.error());
            fail_stream_locked(std::move(r.error()));
        }
    }

    Output::Output(std::atomic<uint32_t> &wake, Events events)
    : wake_(wake),
      ev_(std::move(events)) {
        pw_init(nullptr, nullptr);
        loop_ = pw_thread_loop_new("lyren-pw", nullptr);
        pw_thread_loop_start(loop_);
        PwLock lk(loop_);
        fallback_event_ = pw_loop_add_event(pw_thread_loop_get_loop(loop_), StreamEvents::fallback_to_shared, this);
        ensure_core_locked();
    }

    Output::~Output() {
        {
            PwLock lk(loop_);
            session_id_.fetch_add(1, std::memory_order_acq_rel);
            destroy_stream_locked();
            if (fallback_event_) {
                pw_loop_destroy_source(pw_thread_loop_get_loop(loop_), fallback_event_);
                fallback_event_ = nullptr;
            }
            disconnect_core_locked();
        }
        pw_thread_loop_stop(loop_);
        pw_thread_loop_destroy(loop_);
        pw_deinit();
    }

    void Output::release() {
        PwLock lk(loop_);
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
        if (f.channels > SPA_AUDIO_MAX_CHANNELS) {
            return std::unexpected("This audio file has more channels than PipeWire supports");
        }
        {
            PwLock lk(loop_);
            if (stream_ && !stream_error_.load(std::memory_order_acquire) && pw_stream_get_state(stream_, nullptr) != PW_STREAM_STATE_ERROR && f == fmt_ &&
                (!exclusive_ || exclusive_phase_ == ExclusivePhase::established)) {
                generation_ = generation;
                ++stream_id_;
                active_stream_id_.store(stream_id_, std::memory_order_release);
                session_id_.fetch_add(1, std::memory_order_acq_rel);
                goto reuse_stream;
            }
            session_id_.fetch_add(1, std::memory_order_acq_rel);
            // No process callback runs after destroy_stream_locked returns, so the ring can be rebuilt directly.
            destroy_stream_locked();
            if (stream_error_.exchange(false, std::memory_order_acq_rel)) {
                disconnect_core_locked();
            }
            if (!ensure_core_locked()) {
                log::error("cannot connect to PipeWire");
                update_exclusive_state_locked();
                return std::unexpected("PipeWire is not running");
            }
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

            // In exclusive mode, defer stream creation until playback becomes active so paused tracks do not lock the sink.
            if (exclusive_ && !active_.load(std::memory_order_acquire)) {
                stream_active_.store(false, std::memory_order_release);
                update_exclusive_state_locked();
                return {};
            }

            return create_stream_locked();
        }
    reuse_stream:
        flush(0);
        return {};
    }

    void Output::flush(uint64_t first_frame) {
        eos_.store(UINT64_MAX, std::memory_order_relaxed);
        session_id_.fetch_add(1, std::memory_order_acq_rel);
        drop_to_.store(w_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        flush_base_.store(first_frame, std::memory_order_relaxed);
        const uint32_t seq = flush_seq_.fetch_add(1, std::memory_order_release) + 1;
        PwLock lk(loop_);
        if (!stream_) {
            if (flush_applied_.load(std::memory_order_acquire) != seq) {
                apply_flush_state(seq);
                wake_if_waiting();
            }
            return;
        }
        // Only mutate RT-owned flush state on the control thread once PipeWire has left STREAMING,
        // guaranteeing no RT process() callback is executing concurrently.
        const bool stopped = pw_stream_get_state(stream_, nullptr) != PW_STREAM_STATE_STREAMING;
        if (stopped || drained_state_.load(std::memory_order_acquire)) {
            if (stopped && flush_applied_.load(std::memory_order_acquire) != seq) {
                apply_flush_state(seq);
            }
            drained_state_.store(false, std::memory_order_release);
            const bool want = active_.load(std::memory_order_acquire);
            if (exclusive_ && !want) {
                suspend_stream_locked();
            } else {
                pw_stream_flush(stream_, false);
                pause_ramp_.store(false, std::memory_order_release);
                stream_active_.store(want, std::memory_order_release);
                pw_stream_set_active(stream_, want);
            }
        }
    }

    void Output::process() {
        [[maybe_unused]]
        const ScopedFtzDaz no_denormals;
        pw_buffer *b = pw_stream_dequeue_buffer(stream_);
        if (!b) {
            return;
        }
        spa_data &d = b->buffer->datas[0];
        const size_t ch = fmt_.channels, stride = ch * sizeof(float);
        uint64_t n = d.maxsize / stride;
        if (b->requested) {
            n = std::min<uint64_t>(n, b->requested);
        }
        auto *dst = static_cast<float *>(d.data);

        auto submit = [&] {
            d.chunk->offset = 0;
            d.chunk->stride = static_cast<int32_t>(stride);
            d.chunk->size = static_cast<uint32_t>(n * stride);
            b->size = n;
            pw_stream_queue_buffer(stream_, b);
        };
        if (!volume_ready_.load(std::memory_order_acquire)) {
            // Nothing is audible before our volume is in place.
            std::fill_n(dst, static_cast<size_t>(n) * ch, 0.f);
            submit();
            return;
        }

        auto advance_played = [&](uint64_t frames) {
            const float spd = speed_.load(std::memory_order_relaxed);
            const uint64_t delta_fp = spd == 1.f ? frames * played_scale
                                                 : static_cast<uint64_t>(std::llround(static_cast<double>(frames) * static_cast<double>(spd) * static_cast<double>(played_scale)));
            played_fp_.store(played_fp_.load(std::memory_order_relaxed) + delta_fp, std::memory_order_release);
            played_ns_.store(played_ns_.load(std::memory_order_relaxed) + frames * 1000000000 / fmt_.rate, std::memory_order_relaxed);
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

        // Pad with the last sample if the ring runs out before the ramp reaches silence.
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
            submit();
            if (ramp_.value <= 0.f) {
                const StreamEvents::DeactivateMsg msg{.stream_id = active_stream_id_.load(std::memory_order_acquire)};
                pw_loop_invoke(pw_thread_loop_get_loop(loop_), StreamEvents::deactivate_stream, 0, &msg, sizeof msg, false, this);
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
                    if (cancel_boundary_gen_.load(std::memory_order_acquire) == bnd.generation) {
                        pending_boundary_drain_ = true;
                        pending_boundary_drain_seq_ = cancel_boundary_seq_.load(std::memory_order_relaxed);
                        break;
                    }
                    gain_.store(bnd.gain, std::memory_order_relaxed);
                    floor_base_.store(0, std::memory_order_relaxed);
                    played_fp_.store(0, std::memory_order_release);
                    const StreamEvents::TransitionMsg msg{.session_id = session_id_.load(std::memory_order_acquire), .generation = bnd.generation};
                    pw_loop_invoke(pw_thread_loop_get_loop(loop_), StreamEvents::notify_transition, 0, &msg, sizeof msg, false, this);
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

        submit();

        if (pw_time t{}; pw_stream_get_time_n(stream_, &t, sizeof t) == 0 && t.rate.denom > 0) {
            const uint64_t epoch = timing_epoch_.load(std::memory_order_acquire);
            const uint64_t pw_now = pw_stream_get_nsec(stream_);
            const int64_t steady_now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            const int64_t age_ns = t.now ? static_cast<int64_t>(pw_now - static_cast<uint64_t>(t.now)) : 0;
            publish_timing({
                .epoch = epoch,
                .steady_origin_ns = t.now ? steady_now - age_ns : 0,
                .delay = t.delay,
                .rate_num = t.rate.num,
                .rate_denom = t.rate.denom,
                .queued = t.queued,
                .buffered = t.buffered,
                .size = t.size,
                .stream_rate = fmt_.rate,
                .valid = true,
            });
        }

        if (!draining_ && !drain_delivered_.load(std::memory_order_acquire) && (pending_boundary_drain_ || (offset < n && at_eos))) {
            draining_ = true;
            drained_state_.store(true, std::memory_order_release);
            drain_sequence_.store(pending_boundary_drain_ ? pending_boundary_drain_seq_ : eos_sequence_.load(std::memory_order_relaxed), std::memory_order_release);
            pw_stream_flush(stream_, true);
        }
        wake_if_waiting();
    }

    void Output::set_active(bool on, bool immediate) {
        active_.store(on, std::memory_order_release);
        {
            PwLock lk(loop_);
            if (on) {
                pause_ramp_.store(false, std::memory_order_release);
                if (!stream_ && fmt_.rate > 0 && !stream_error_.load(std::memory_order_acquire)) {
                    if (!ensure_core_locked()) {
                        fail_stream_locked("PipeWire is not running");
                    } else if (auto r = create_stream_locked(); !r) {
                        log::warn("pipewire stream start failed: {}", r.error());
                        fail_stream_locked(std::move(r.error()));
                    }
                } else if (stream_ && !stream_active_.load(std::memory_order_acquire)) {
                    stream_active_.store(true, std::memory_order_release);
                    pw_stream_set_active(stream_, true);
                }
            } else {
                if (!stream_ || immediate || !stream_active_.load(std::memory_order_acquire) || !volume_ready_.load(std::memory_order_acquire) ||
                    drained_state_.load(std::memory_order_acquire) || pw_stream_get_state(stream_, nullptr) != PW_STREAM_STATE_STREAMING) {
                    suspend_stream_locked();
                } else {
                    // Keep the stream running for ~10 ms while process() fades the audio down to silence.
                    pause_ramp_.store(true, std::memory_order_release);
                }
            }
        }
        if (!on) {
            publish({});
        }
    }

    void Output::set_volume(float linear) {
        PwLock lk(loop_);
        volume_ = linear;
        if (stream_ && volume_ready_) {
            apply_volume();
        }
    }

    void Output::set_output(std::string_view node_name, bool rate_passthrough, bool exclusive) {
        PwLock lk(loop_);
        const bool reconnect_needed = target_device_ != node_name || exclusive_ != exclusive || (rate_passthrough_ || exclusive_) != (rate_passthrough || exclusive);
        target_device_ = node_name;
        rate_passthrough_ = rate_passthrough;
        exclusive_ = exclusive;
        if (!reconnect_needed) {
            return;
        }
        if (stream_ && !stream_error_.load(std::memory_order_acquire)) {
            if (exclusive_ && !active_.load(std::memory_order_acquire)) {
                suspend_stream_locked();
            } else {
                reconnect_stream_locked();
            }
        } else {
            update_exclusive_state_locked();
        }
    }

    void Output::set_name(std::string name) {
        PwLock lk(loop_);
        name_ = std::move(name);
        if (stream_) {
            spa_dict_item item = SPA_DICT_ITEM_INIT(PW_KEY_MEDIA_NAME, name_.c_str());
            spa_dict dict = SPA_DICT_INIT(&item, 1);
            pw_stream_update_properties(stream_, &dict);
        }
    }

    void Output::apply_volume() {
        std::array<float, SPA_AUDIO_MAX_CHANNELS> v;
        std::fill_n(v.begin(), fmt_.channels, volume_);
        volume_set_ = std::chrono::steady_clock::now();
        pw_stream_set_control(stream_, SPA_PROP_channelVolumes, fmt_.channels, v.data(), 0);
        log::debug("stream volume {:.3f}", volume_);
    }

} // namespace lyren::audio
