#pragma once
// Realtime helpers shared by the PipeWire and CoreAudio output backends.
#if defined(__x86_64__)
#include <xmmintrin.h>
#endif

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace lyren::audio {

    namespace {
        void clamp_pcm(float *__restrict samples, size_t count) {
            for (size_t i = 0; i < count; ++i) {
                samples[i] = std::clamp(samples[i], -1.f, 1.f);
            }
        }

        // Enables hardware Flush-To-Zero and Denormals-Are-Zero for the realtime DSP callback so decaying
        // filter tails in EQ and Meter never hit subnormal microcode assists mid-block.
        struct ScopedFtzDaz {
#if defined(__x86_64__)
            unsigned int saved = _mm_getcsr();
            ScopedFtzDaz() noexcept {
                _mm_setcsr(saved | 0x8040u);
            }
            ~ScopedFtzDaz() noexcept {
                _mm_setcsr(saved);
            }
#elif defined(__aarch64__)
            uint64_t saved = 0;
            ScopedFtzDaz() noexcept {
                asm volatile("mrs %0, fpcr" : "=r"(saved));
                const uint64_t ftz = saved | (1ull << 24);
                asm volatile("msr fpcr, %0" : : "r"(ftz) : "memory");
            }
            ~ScopedFtzDaz() noexcept {
                asm volatile("msr fpcr, %0" : : "r"(saved) : "memory");
            }
#else
            ScopedFtzDaz() noexcept = default;
            ~ScopedFtzDaz() noexcept = default;
#endif
            ScopedFtzDaz(const ScopedFtzDaz &) = delete;
            ScopedFtzDaz &operator=(const ScopedFtzDaz &) = delete;
        };
    } // namespace

} // namespace lyren::audio
