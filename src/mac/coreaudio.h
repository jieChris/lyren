#pragma once
// C interface to CoreAudio output (coreaudio.m): one AUHAL unit pulling interleaved Float32 through a render callback.
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lymac_audio lymac_audio;

// Runs on CoreAudio's realtime IO thread.
typedef void (*lymac_render_fn)(void *ctx, float *out, uint32_t frames);

// Plays to device_uid, or to the system's default output when that is "" or not connected. The unit stays on the device
// it opened; reopen it once lymac_audio_on_device says no. match_rate sets the device's nominal rate to rate when it can.
// Returns NULL with a message in err.
lymac_audio *lymac_audio_new(const char *device_uid, double rate, uint32_t channels, int match_rate, lymac_render_fn render, void *ctx, char *err,
                             size_t err_size);
// Synchronous: no render callback runs once stop or free returns.
int lymac_audio_start(lymac_audio *a);
void lymac_audio_stop(lymac_audio *a);
void lymac_audio_free(lymac_audio *a);
// Whether device_uid still leads to the device the unit plays to.
int lymac_audio_on_device(lymac_audio *a, const char *device_uid);
double lymac_audio_device_rate(lymac_audio *a);
// Device frames between a render callback and its first frame reaching the speaker.
uint32_t lymac_audio_latency_frames(lymac_audio *a);

typedef struct {
    uint32_t id;
    char uid[256];
    char name[256];
} lymac_audio_device;
int lymac_audio_devices(lymac_audio_device *out, int max);
// cb runs on a CoreAudio thread whenever devices come or go, or the default output changes; NULL stops.
void lymac_audio_watch(void (*cb)(void *ctx), void *ctx);

#ifdef __cplusplus
}
#endif
