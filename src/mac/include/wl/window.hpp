#pragma once
// The main window as an NSWindow with a full-size content view (see src/wl/window.hpp). The system draws the
// traffic lights, shadow and rounded corners, so there is no shadow margin; the app's title bar still moves it.
#include <array>
#include <functional>
#include <optional>
#include <string>
#include <utility>

#include "wl/surface.hpp"

namespace lyren::wl {

    class Window : public Surface {
    public:
        struct Callbacks {
            std::move_only_function<void(std::optional<bool> fullscreen)> configure;
            std::move_only_function<void()> close;
            std::move_only_function<void()> frame;
            std::move_only_function<void(const PointerEvent &)> pointer;
            std::move_only_function<void(const KeyEvent &)> key;
            std::move_only_function<void(bool)> focus;
            std::move_only_function<void(const TextInputEvent &)> text_input;
        };

        Window(Display &display, Callbacks cb, int width, int height);
        ~Window() override;

        int width() const {
            return width_;
        }
        int height() const {
            return height_;
        }
        std::pair<int, int> normal_size() const;
        int margin() const {
            return 0;
        }
        uint32_t buffer_width() const {
            return buffer_px(width_);
        }
        uint32_t buffer_height() const {
            return buffer_px(height_);
        }
        // The app draws the title bar and moves the window by it; the window buttons are the system's.
        bool client_side() const {
            return true;
        }
        bool maximized() const {
            return maximized_;
        }
        bool fullscreen() const {
            return fullscreen_;
        }
        bool activated() const {
            return activated_;
        }
        bool configure_pending() const {
            return dirty_;
        }

        void set_title(const std::string &title);
        void set_shadow(int, int) {}

        void move();
        void resize(uint32_t) {}
        void set_size(int width, int height);
        void show_menu(int, int) {}
        void minimize();
        // The title bar's double click, which System Settings may turn into minimize or nothing.
        void toggle_maximize();
        void set_fullscreen(bool on);
        // The theme behind the content, for the system's window buttons and what shows before a frame arrives.
        void set_backdrop(bool dark, const std::array<float, 3> &rgb);
        // How far the system's window buttons show, 0..1. In fullscreen they come with the menu bar and always show.
        void set_buttons_opacity(float opacity);
        void activate(const std::string &token, wl_surface *source = nullptr);

        void prepare_present();

        void on_pointer(const PointerEvent &e) override {
            cb_.pointer(e);
        }
        void on_key(const KeyEvent &e) override {
            cb_.key(e);
        }
        void on_keyboard_focus(bool f) override {
            activated_ = f;
            cb_.focus(f);
        }
        void on_text_input(const TextInputEvent &e) override {
            cb_.text_input(e);
        }

        void geometry(int w, int h, double scale, bool fullscreen, bool maximized) override;
        void close_requested() override {
            cb_.close();
        }

    private:
        void on_frame_done() override {
            cb_.frame();
        }

        Callbacks cb_;
        int width_, height_;
        bool maximized_ = false, fullscreen_ = false, activated_ = false;
        bool dirty_ = true;
        std::optional<std::pair<bool, std::array<float, 3>>> backdrop_;
        float buttons_opacity_ = 1;
    };

} // namespace lyren::wl
