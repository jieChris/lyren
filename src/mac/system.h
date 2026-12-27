#pragma once
// C interface to macOS desktop services (system.m): appearance, Now Playing and the status item.
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Calls cb now and whenever the system appearance flips between light and dark; cb == NULL stops.
void lymac_watch_appearance(void (*cb)(void *ctx, int dark), void *ctx);

// Now Playing and the media keys (MPRemoteCommandCenter).
enum {
    lymac_cmd_play,
    lymac_cmd_pause,
    lymac_cmd_toggle,
    lymac_cmd_stop,
    lymac_cmd_next,
    lymac_cmd_previous,
    lymac_cmd_seek, // value: absolute position in seconds
};
typedef struct {
    const char *title, *artist, *album;
    double duration, position, rate; // rate 0 while paused
    int playing;                     // 0 stopped, 1 playing, 2 paused
    int can_next, can_prev, can_seek;
} lymac_now_playing;
void lymac_media_start(void (*cb)(void *ctx, int command, double value), void *ctx);
void lymac_media_update(const lymac_now_playing *s);
void lymac_media_artwork(const uint8_t *encoded, size_t size); // PNG/JPEG bytes, or NULL to clear
void lymac_media_stop(void);

// The menu bar status item. clicks: 0 left (activate), 1 right (menu at screen point, top-left origin), 2 middle.
void lymac_status_start(const uint8_t *rgba, int width, int height, void (*cb)(void *ctx, int click, int x, int y), void (*scroll)(void *ctx, double dy),
                        void *ctx);
void lymac_status_tooltip(const char *text);
void lymac_status_stop(void);

// Whether another process of this app is running.
int lymac_other_instance(void);

#ifdef __cplusplus
}
#endif
