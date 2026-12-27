// The platform-neutral half of Output: the ring, boundaries, flush state, timing snapshot and position. The stream
// itself lives in output.cpp (PipeWire) or src/mac/audio_output.cpp (CoreAudio).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>

#include "audio/output.hpp"
#include "audio/tempo.hpp"

namespace lyren::audio {

    void Output::publish_timing(const TimingSnapshot &snap) {
        const uint32_t v = timing_ver_.load(std::memory_order_relaxed);
        timing_ver_.store(v + 1, std::memory_order_relaxed);
        timing_.epoch.store(snap.epoch, std::memory_order_release);
        timing_.steady_origin_ns.store(snap.steady_origin_ns, std::memory_order_release);
        timing_.delay.store(snap.delay, std::memory_order_release);
        timing_.rate_num.store(snap.rate_num, std::memory_order_release);
        timing_.rate_denom.store(snap.rate_denom, std::memory_order_release);
        timing_.queued.store(snap.queued, std::memory_order_release);
        timing_.buffered.store(snap.buffered, std::memory_order_release);
        timing_.size.store(snap.size, std::memory_order_release);
        timing_.stream_rate.store(snap.stream_rate, std::memory_order_release);
        timing_.valid.store(snap.valid, std::memory_order_release);
        timing_ver_.store(v + 2, std::memory_order_release);
    }

    Output::TimingSnapshot Output::read_timing() const {
        const uint64_t expected_epoch = timing_epoch_.load(std::memory_order_acquire);
        for (int tries = 0; tries < 4; ++tries) {
            const uint32_t v1 = timing_ver_.load(std::memory_order_acquire);
            if ((v1 & 1u) != 0) {
                continue;
            }
            TimingSnapshot snap;
            snap.epoch = timing_.epoch.load(std::memory_order_acquire);
            snap.steady_origin_ns = timing_.steady_origin_ns.load(std::memory_order_acquire);
            snap.delay = timing_.delay.load(std::memory_order_acquire);
            snap.rate_num = timing_.rate_num.load(std::memory_order_acquire);
            snap.rate_denom = timing_.rate_denom.load(std::memory_order_acquire);
            snap.queued = timing_.queued.load(std::memory_order_acquire);
            snap.buffered = timing_.buffered.load(std::memory_order_acquire);
            snap.size = timing_.size.load(std::memory_order_acquire);
            snap.stream_rate = timing_.stream_rate.load(std::memory_order_acquire);
            snap.valid = timing_.valid.load(std::memory_order_acquire);
            if (timing_ver_.load(std::memory_order_relaxed) == v1) {
                if (snap.valid && snap.epoch == expected_epoch) {
                    return snap;
                }
                return {};
            }
        }
        return {};
    }

    void Output::apply_flush_state(uint32_t s) {
        flush_seen_ = s;
        const uint64_t fb = flush_base_.load(std::memory_order_relaxed);
        r_.store(drop_to_.load(std::memory_order_relaxed), std::memory_order_seq_cst);
        floor_base_.store(fb, std::memory_order_relaxed);
        played_fp_.store(fb * played_scale, std::memory_order_release);
        boundary_read_.store(boundary_write_.load(std::memory_order_acquire), std::memory_order_seq_cst);
        cancel_boundary_gen_.store(0, std::memory_order_relaxed);
        draining_ = false;
        drained_state_.store(false, std::memory_order_release);
        drain_delivered_.store(false, std::memory_order_release);
        pending_boundary_drain_ = false;
        pending_boundary_drain_seq_ = 0;
        flush_fading_ = false;
        ramp_.value = 0.f;
        std::ranges::fill(last_frame_, 0.f);
        eq_.reset();
        meter_.reset(fmt_.rate);
        flush_applied_.store(s, std::memory_order_seq_cst);
    }

    void Output::wake_if_waiting() {
        const size_t want = waiting_space_.load(std::memory_order_seq_cst);
        if (want == 0) {
            return;
        }
        const bool ready = want == std::numeric_limits<size_t>::max() ? can_mark_boundary() : space() >= want;
        if (ready) {
            wake_.fetch_add(1, std::memory_order_release);
            wake_.notify_one();
        }
    }

    size_t Output::space() const {
        // Never let the producer overwrite ring slots while a flush is still pending on the RT/state-transition side.
        if (flush_applied_.load(std::memory_order_seq_cst) != flush_seq_.load(std::memory_order_acquire)) {
            return 0;
        }
        const uint64_t used = w_.load(std::memory_order_relaxed) - r_.load(std::memory_order_seq_cst);
        return used >= cap_ ? 0 : cap_ - static_cast<size_t>(used);
    }

    size_t Output::queued() const {
        const uint64_t r = r_.load(std::memory_order_seq_cst);
        const uint64_t w = w_.load(std::memory_order_acquire);
        return w > r ? static_cast<size_t>(w - r) : 0;
    }

    void Output::write(const float *samples, size_t frames) {
        contract_assert(ring_ && cap_ > 0 && (frames == 0 || samples != nullptr) && frames <= space());
        const uint64_t w = w_.load(std::memory_order_relaxed);
        const size_t at = w % cap_;
        const size_t first = std::min(frames, cap_ - at) * fmt_.channels;
        std::memcpy(ring_.get() + at * fmt_.channels, samples, first * sizeof(float));
        if (const size_t rest = frames * fmt_.channels - first; rest > 0) {
            std::memcpy(ring_.get(), samples + first, rest * sizeof(float));
        }
        w_.store(w + frames, std::memory_order_release);
    }

    void Output::sync_eq() {
        const uint32_t v1 = eq_ver_.load(std::memory_order_acquire);
        if ((v1 & 1u) != 0 || v1 == eq_seen_) {
            return;
        }
        EqSettings snap;
        snap.enabled = eq_enabled_.load(std::memory_order_acquire);
        snap.preamp = eq_preamp_.load(std::memory_order_acquire);
        for (size_t i = 0; i < eq_band_count; ++i) {
            snap.bands[i] = eq_bands_[i].load(std::memory_order_acquire);
        }
        const uint32_t v2 = eq_ver_.load(std::memory_order_relaxed);
        if (v1 != v2) {
            // Writer updated mid-read; retry next cycle for a tear-free snapshot.
            return;
        }
        eq_.configure(snap);
        eq_seen_ = v1;
    }

    void Output::finish(uint64_t sequence) {
        eos_sequence_.store(sequence, std::memory_order_relaxed);
        eos_.store(w_.load(std::memory_order_relaxed), std::memory_order_release);
    }

    bool Output::can_mark_boundary() const {
        if (flush_applied_.load(std::memory_order_seq_cst) != flush_seq_.load(std::memory_order_acquire)) {
            return false;
        }
        return boundary_write_.load(std::memory_order_relaxed) - boundary_read_.load(std::memory_order_seq_cst) < boundary_slots;
    }

    bool Output::has_boundary(uint64_t generation) const {
        const uint32_t br = boundary_read_.load(std::memory_order_seq_cst);
        const uint32_t bw = boundary_write_.load(std::memory_order_relaxed);
        for (uint32_t i = br; i != bw; ++i) {
            if (boundaries_[i % boundary_slots].generation == generation) {
                return true;
            }
        }
        return false;
    }

    void Output::mark_boundary(uint64_t generation, float next_gain) {
        contract_assert(can_mark_boundary());
        const uint32_t bw = boundary_write_.load(std::memory_order_relaxed);
        boundaries_[bw % boundary_slots] = {.pos = w_.load(std::memory_order_relaxed), .generation = generation, .gain = next_gain};
        boundary_write_.store(bw + 1, std::memory_order_release);
    }

    void Output::cancel_boundary(uint64_t generation, uint64_t drain_sequence) {
        cancel_boundary_seq_.store(drain_sequence, std::memory_order_relaxed);
        cancel_boundary_gen_.store(generation, std::memory_order_seq_cst);
    }

    void Output::publish(Levels l) {
        level_[0].store(l.all, std::memory_order_relaxed), level_[1].store(l.low, std::memory_order_relaxed);
        level_[2].store(l.mid, std::memory_order_relaxed), level_[3].store(l.high, std::memory_order_relaxed);
    }

    void Output::set_speed(float speed) {
        speed_.store(clamp_speed(speed), std::memory_order_relaxed);
    }

    void Output::set_eq(const EqSettings &eq) {
        eq_ver_.fetch_add(1, std::memory_order_relaxed);
        eq_enabled_.store(eq.enabled, std::memory_order_release);
        eq_preamp_.store(eq.preamp, std::memory_order_release);
        for (size_t i = 0; i < eq_band_count; ++i) {
            eq_bands_[i].store(eq.bands[i], std::memory_order_release);
        }
        eq_ver_.fetch_add(1, std::memory_order_release);
    }

    std::vector<AudioDevice> Output::devices() const {
        std::lock_guard lk(devices_mutex_);
        return devices_;
    }

    uint32_t Output::graph_rate() {
        const TimingSnapshot snap = read_timing();
        return snap.valid ? snap.rate_denom : 0;
    }

    uint64_t Output::position() {
        if (flush_applied_.load(std::memory_order_acquire) != flush_seq_.load(std::memory_order_acquire)) {
            return flush_base_.load(std::memory_order_acquire);
        }
        const double played = static_cast<double>(played_fp_.load(std::memory_order_acquire)) / static_cast<double>(played_scale);
        const TimingSnapshot snap = read_timing();
        if (!snap.valid || !stream_active_.load(std::memory_order_acquire) || snap.rate_denom == 0 || snap.stream_rate == 0) {
            return static_cast<uint64_t>(played);
        }
        // Frames handed to PipeWire minus what is still queued, in the resampler and on the way to the device, plus
        // what the device played since the last graph cycle.
        const double rate = static_cast<double>(snap.stream_rate);
        const double spd = static_cast<double>(speed_.load(std::memory_order_relaxed));
        const double delay = static_cast<double>(std::max<int64_t>(snap.delay, 0)) * snap.rate_num * rate / snap.rate_denom;
        const int64_t steady_now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const double since = active_.load(std::memory_order_acquire) && snap.steady_origin_ns
                                 ? std::clamp(static_cast<double>(steady_now - snap.steady_origin_ns) * 1e-9 * rate, 0.0, static_cast<double>(snap.size))
                                 : 0.0;
        const double audible = played - (static_cast<double>(snap.queued) + static_cast<double>(snap.buffered) + delay - since) * spd;
        return static_cast<uint64_t>(std::max(static_cast<double>(floor_base_.load(std::memory_order_acquire)), std::min(audible, played)));
    }

    double Output::latency_ms() {
        const TimingSnapshot snap = read_timing();
        if (!snap.valid || snap.rate_denom == 0 || snap.stream_rate == 0) {
            return -1.0;
        }
        const double graph_delay_s = static_cast<double>(std::max<int64_t>(snap.delay, 0)) * snap.rate_num / snap.rate_denom;
        const double stream_buf_s = static_cast<double>(snap.queued + snap.buffered) / static_cast<double>(snap.stream_rate);
        return (graph_delay_s + stream_buf_s) * 1000.0;
    }

} // namespace lyren::audio
