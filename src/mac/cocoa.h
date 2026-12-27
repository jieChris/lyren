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

// A normal start, called before lymac_app_init: takes a place in the Dock and comes to the front. Without it, as in
// tests and scripted runs, windows show without taking the keyboard from whoever uses the desktop.
void lymac_app_interactive(void);
typedef struct {
    void *ctx;
    void (*quit)(void *ctx);                                     // ⌘Q and the Dock's Quit
    void (*reopen)(void *ctx);                                   // the Dock icon was clicked
    void (*settings)(void *ctx);                                 // ⌘,
    void (*open)(void *ctx, const char *const *uris, int count); // from Finder, or dropped on the Dock icon
} lymac_app_callbacks;
// Sets up NSApplication.
void lymac_app_init(const lymac_app_callbacks *cb);
enum {
    lymac_menu_about,
    lymac_menu_settings,
    lymac_menu_hide,
    lymac_menu_hide_others,
    lymac_menu_show_all,
    lymac_menu_quit,
    lymac_menu_window,
    lymac_menu_minimize,
    lymac_menu_zoom,
    lymac_menu_close,
    lymac_menu_fullscreen,
    lymac_menu_count,
};
// Builds the menu bar; titles holds lymac_menu_count strings.
void lymac_app_menu(const char *const *titles);
void lymac_app_activate(void);
void lymac_open_external(const char *target); // URL or file path

// Whether Finder opens audio files with this app. An unbundled build, which cannot be chosen, says it does.
int lymac_is_default_player(void);
// macOS has the user confirm every audio type, one after another; ok is 0 once one is turned down.
void lymac_make_default_player(void (*done)(void *ctx, int ok), void *ctx);

enum {
    lymac_hot_play_pause,
    lymac_hot_previous,
    lymac_hot_next,
    lymac_hot_lyrics,
    lymac_hot_count,
};
typedef struct {
    uint32_t keysym, mods;
} lymac_hot_key;
// Takes lymac_hot_count keys system-wide in place of the previous ones; keysym 0 leaves one out.
void lymac_hot_keys(const lymac_hot_key *keys, void (*pressed)(void *ctx, int which), void *ctx);

// The main window.
lymac_view *lymac_window_new(const lymac_callbacks *cb, int width, int height);
// Orders a new window or panel in on the next turn of the run loop: becoming key reports focus, which the owner can
// only handle once it is fully built.
void lymac_view_show(lymac_view *v);
void lymac_window_set_title(lymac_view *v, const char *title);
void lymac_window_set_size(lymac_view *v, int width, int height);
void lymac_window_normal_size(lymac_view *v, int *width, int *height);
void lymac_window_move(lymac_view *v); // drag the window with the mouse button still down
void lymac_window_minimize(lymac_view *v);
// A double click on the title bar: zooms, minimizes or does nothing, as set in System Settings.
void lymac_window_titlebar_action(lymac_view *v);
void lymac_window_set_buttons_opacity(lymac_view *v, float opacity);
// The theme behind the content: the look of the system's window buttons, and what shows before a frame arrives.
void lymac_window_set_backdrop(lymac_view *v, int dark, float r, float g, float b);
void lymac_window_fullscreen(lymac_view *v, int on);
void lymac_window_activate(lymac_view *v);

// A transparent panel over a screen. level: 0 below windows, 1 above them, 2 above everything (menus).
lymac_view *lymac_panel_new(const lymac_callbacks *cb, int level, uint32_t display_id, int cover_panels, int keyboard);
// Where the panel takes the pointer. It also sees it move within 32 points above and below, where clicks fall through.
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
// The size of the notch at the top centre of a screen, 0 by 0 without one.
void lymac_screen_notch(uint32_t display_id, float *width, float *height);
void lymac_watch_screens(void (*cb)(void *ctx), void *ctx);

// Pasteboard. get returns a malloc'd string (free() it), or NULL.
void lymac_clipboard_set(const char *data, unsigned long size, int png);
char *lymac_clipboard_get_text(void);

#ifdef __cplusplus
}
#endif
