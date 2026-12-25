#pragma once
// Layer surfaces as borderless, transparent NSPanels covering a screen (see src/wl/layer.hpp). Clicks outside the
// input rectangle fall through to whatever is below.
#include <array>
#include <cstdint>
#include <functional>

#include "wl/surface.hpp"

namespace lyren::wl {

    enum class Layer : uint8_t {
        bottom,
        top,
        overlay,
    };

    enum class LayerKeyboard : uint8_t {
        none,
        exclusive,
    };

    struct LayerOptions {
        Layer layer = Layer::top;
        const char *name = "lyren-layer";
        wl_output *output = nullptr;
        bool cover_panels = false; // cover the menu bar and Dock too
        LayerKeyboard keyboard = LayerKeyboard::none;
    };

    class LayerSurface : public Surface {
    public:
        using Options = LayerOptions;

        struct Callbacks {
            std::move_only_function<void()> configure;
            std::move_only_function<void()> closed;
            std::move_only_function<void()> frame;
            std::move_only_function<void(const PointerEvent &)> pointer;
            std::move_only_function<void(const KeyEvent &)> key;
            std::move_only_function<void(bool)> focus;
        };

        LayerSurface(Display &display, Callbacks cb, Options options = {});
        ~LayerSurface() override;

        int width() const {
            return width_;
        }
        int height() const {
            return height_;
        }
        uint32_t buffer_width() const {
            return buffer_px(width_);
        }
        uint32_t buffer_height() const {
            return buffer_px(height_);
        }
        bool needs_commit() const {
            return dirty_;
        }

        void set_input(int x, int y, int w, int h);
        void prepare_present();

        void on_pointer(const PointerEvent &e) override {
            if (cb_.pointer) {
                cb_.pointer(e);
            }
        }
        void on_key(const KeyEvent &e) override {
            if (cb_.key) {
                cb_.key(e);
            }
        }
        void on_keyboard_focus(bool focused) override {
            if (cb_.focus) {
                cb_.focus(focused);
            }
        }

        void geometry(int w, int h, double scale, bool fullscreen, bool maximized) override;

    private:
        void on_frame_done() override {
            if (cb_.frame) {
                cb_.frame();
            }
        }

        Callbacks cb_;
        int width_ = 0, height_ = 0;
        std::array<int, 4> input_{};
        bool dirty_ = true;
    };

} // namespace lyren::wl
