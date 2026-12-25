#pragma once
// C interface to the Cocoa backend (cocoa.m, built by Apple Clang). Coordinates are logical points with the origin at
// the top-left of the view (or screen); keys arrive as xkb keysyms with wl::mod_* modifier bits.
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lymac_view lymac_view;

enum {
    lymac_ptr_enter,
    lymac_ptr_leave,
    lymac_ptr_motion,
    lymac_ptr_press,
    lymac_ptr_release,
    lymac_ptr_scroll,
};

typedef struct {
    int type;
    float x, y;
    uint32_t button; // evdev code (BTN_LEFT ...)
    uint32_t time;   // ms
    float dx, dy;
    int wheel, stop;
} lymac_pointer;

typedef struct lymac_callbacks {
    void *ctx;
    void (*pointer)(void *ctx, const lymac_pointer *e);
    void (*key)(void *ctx, uint32_t keysym, const char *text, int pressed, int repeat);
    // One input method batch: preedit (cursor is a byte offset, -1 hidden) and committed text.
    void (*text)(void *ctx, const char *preedit, int preedit_cursor, const char *commit);
    void (*mods)(void *ctx, uint32_t mods);
    void (*focus)(void *ctx, int focused);
    void (*geometry)(void *ctx, int width, int height, double scale, int fullscreen, int maximized);
    void (*close)(void *ctx);
    void (*frame)(void *ctx);
    void (*drop)(void *ctx, const char *const *uris, int count);
} lymac_callbacks;

// Sets up NSApplication with its menu; quit runs for ⌘Q and the Dock's Quit, reopen when the Dock icon is clicked.
void lymac_app_init(void (*quit)(void *ctx), void (*reopen)(void *ctx), void *ctx);
void lymac_app_activate(void);
void lymac_open_external(const char *target); // URL or file path

// The main window.
lymac_view *lymac_window_new(const lymac_callbacks *cb, int width, int height);
// Orders a new window or panel in. Separate from creation because becoming key reports focus,
// which the owner can only handle once it holds the view.
void lymac_view_show(lymac_view *v);
void lymac_window_set_title(lymac_view *v, const char *title);
void lymac_window_set_size(lymac_view *v, int width, int height);
void lymac_window_normal_size(lymac_view *v, int *width, int *height);
void lymac_window_move(lymac_view *v); // drag the window with the mouse button still down
void lymac_window_minimize(lymac_view *v);
void lymac_window_zoom(lymac_view *v);
void lymac_window_fullscreen(lymac_view *v, int on);
void lymac_window_activate(lymac_view *v);

// A transparent panel over a screen. level: 0 below windows, 1 above them, 2 above everything (menus).
lymac_view *lymac_panel_new(const lymac_callbacks *cb, int level, uint32_t display_id, int cover_panels, int keyboard);
void lymac_panel_set_input(lymac_view *v, int x, int y, int width, int height);

void lymac_view_free(lymac_view *v);
void *lymac_view_layer(lymac_view *v); // CAMetalLayer *
void lymac_view_request_frame(lymac_view *v);
void lymac_view_set_text_input(lymac_view *v, int enabled, int x, int y, int width, int height);

void lymac_set_cursor(int cursor); // wl::Cursor

// Screens.
typedef struct {
    uint32_t id;
    char name[128];
} lymac_screen;
int lymac_screens(lymac_screen *out, int max);
void lymac_watch_screens(void (*cb)(void *ctx), void *ctx);

// Pasteboard. get returns a malloc'd string (free() it), or NULL.
void lymac_clipboard_set(const char *data, unsigned long size, int png);
char *lymac_clipboard_get_text(void);

#ifdef __cplusplus
}
#endif
