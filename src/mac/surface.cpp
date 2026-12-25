#include "wl/surface.hpp"

#include <string>
#include <vector>

#include "mac/cocoa.h"
#include "wl/clipboard.hpp"
#include "wl/display.hpp"

namespace lyren::wl {

    namespace {
        Surface &self(void *ctx) {
            return *static_cast<Surface *>(ctx);
        }
    } // namespace

    // Cocoa reports to the surface; the seat keeps focus and modifiers the way wl::Input does.
    struct SurfaceCallbacks {
        static lymac_callbacks make(Surface &s) {
            return {
                .ctx = &s,
                .pointer =
                    [](void *ctx, const lymac_pointer *e) {
                        self(ctx).display_.input->pointer(self(ctx), {.type = static_cast<PointerEvent::Type>(e->type),
                                                                      .x = e->x,
                                                                      .y = e->y,
                                                                      .button = e->button,
                                                                      .time = e->time,
                                                                      .dx = e->dx,
                                                                      .dy = e->dy,
                                                                      .wheel = e->wheel != 0,
                                                                      .stop = e->stop != 0});
                    },
                .key =
                    [](void *ctx, uint32_t keysym, const char *text, int pressed, int repeat) {
                        self(ctx).display_.input->key(self(ctx), {.keysym = keysym, .text = text, .pressed = pressed != 0, .repeat = repeat != 0});
                    },
                .text =
                    [](void *ctx, const char *preedit, int cursor, const char *commit) {
                        self(ctx).display_.input->text(self(ctx), {.preedit = preedit, .preedit_cursor = cursor, .commit = commit});
                    },
                .mods =
                    [](void *ctx, uint32_t mods) {
                        self(ctx).display_.input->set_mods(mods);
                    },
                .focus =
                    [](void *ctx, int focused) {
                        self(ctx).display_.input->focus(self(ctx), focused != 0);
                    },
                .geometry =
                    [](void *ctx, int w, int h, double scale, int fullscreen, int maximized) {
                        self(ctx).geometry(w, h, scale, fullscreen != 0, maximized != 0);
                    },
                .close =
                    [](void *ctx) {
                        self(ctx).close_requested();
                    },
                .frame =
                    [](void *ctx) {
                        self(ctx).frame_done();
                    },
                .drop =
                    [](void *ctx, const char *const *uris, int count) {
                        auto &clip = *self(ctx).display_.clipboard;
                        if (clip.on_drop) {
                            clip.on_drop(std::vector<std::string>(uris, uris + count));
                        }
                    },
            };
        }
    };

    Surface::~Surface() {
        display_.input->detach(this);
        if (view_) {
            lymac_view_free(view_);
        }
    }

    wl_surface *Surface::surface() const {
        return static_cast<wl_surface *>(lymac_view_layer(view_));
    }

    void Surface::attach(lymac_view *view) {
        view_ = view;
        lymac_view_show(view_);
    }

    void Surface::request_frame() {
        frame_pending_ = true;
        lymac_view_request_frame(view_);
    }

    void Surface::frame_done() {
        frame_pending_ = false;
        on_frame_done();
    }

    lymac_callbacks Surface::callbacks() {
        return SurfaceCallbacks::make(*this);
    }

} // namespace lyren::wl
