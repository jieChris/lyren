#include "wl/window.hpp"

#include "mac/cocoa.h"

namespace lyren::wl {

    Window::Window(Display &display, Callbacks cb, int width, int height)
    : Surface(display),
      cb_(std::move(cb)),
      width_(width),
      height_(height) {
        const lymac_callbacks c = callbacks();
        attach(lymac_window_new(&c, width, height));
    }

    Window::~Window() = default;

    void Window::geometry(int w, int h, double scale, bool fullscreen, bool maximized) {
        const bool state = fullscreen != fullscreen_;
        width_ = w, height_ = h, scale_ = scale;
        fullscreen_ = fullscreen, maximized_ = maximized;
        dirty_ = true;
        cb_.configure(state || !view_ ? std::optional{fullscreen} : std::nullopt);
    }

    std::pair<int, int> Window::normal_size() const {
        int w = width_, h = height_;
        lymac_window_normal_size(view_, &w, &h);
        return {w, h};
    }

    void Window::set_title(const std::string &title) {
        lymac_window_set_title(view_, title.c_str());
    }

    void Window::move() {
        lymac_window_move(view_);
    }

    void Window::set_size(int width, int height) {
        lymac_window_set_size(view_, width, height);
    }

    void Window::minimize() {
        lymac_window_minimize(view_);
    }

    void Window::toggle_maximize() {
        lymac_window_titlebar_action(view_);
    }

    void Window::set_backdrop(bool dark, const std::array<float, 3> &rgb) {
        if (backdrop_ != std::pair{dark, rgb}) {
            backdrop_ = {dark, rgb};
            lymac_window_set_backdrop(view_, dark, rgb[0], rgb[1], rgb[2]);
        }
    }

    void Window::set_buttons_opacity(float opacity) {
        opacity = fullscreen_ ? 1.f : opacity;
        if (buttons_opacity_ != opacity) {
            buttons_opacity_ = opacity;
            lymac_window_set_buttons_opacity(view_, opacity);
        }
    }

    void Window::set_fullscreen(bool on) {
        lymac_window_fullscreen(view_, on);
    }

    void Window::activate(const std::string &, wl_surface *) {
        lymac_window_activate(view_);
    }

    void Window::prepare_present() {
        dirty_ = false;
        request_frame();
    }

} // namespace lyren::wl
