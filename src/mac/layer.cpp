#include "wl/layer.hpp"

#include "mac/cocoa.h"

namespace lyren::wl {

    LayerSurface::LayerSurface(Display &display, Callbacks cb, Options options)
    : Surface(display),
      cb_(std::move(cb)) {
        const lymac_callbacks c = callbacks();
        attach(lymac_panel_new(&c, static_cast<int>(options.layer), static_cast<uint32_t>(reinterpret_cast<uintptr_t>(options.output)), options.cover_panels,
                               options.keyboard == LayerKeyboard::exclusive));
    }

    LayerSurface::~LayerSurface() = default;

    void LayerSurface::geometry(int w, int h, double scale, bool, bool) {
        width_ = w, height_ = h, scale_ = scale;
        dirty_ = true;
        if (cb_.configure) {
            cb_.configure();
        }
    }

    void LayerSurface::set_input(int x, int y, int w, int h) {
        if (input_ != std::array{x, y, w, h}) {
            input_ = {x, y, w, h};
            lymac_panel_set_input(view_, x, y, w, h);
        }
    }

    void LayerSurface::prepare_present() {
        dirty_ = false;
        request_frame();
    }

} // namespace lyren::wl
