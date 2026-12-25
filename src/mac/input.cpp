#include "wl/input.hpp"

#include "mac/cocoa.h"
#include "wl/surface.hpp"

namespace lyren::wl {

    void Input::set_cursor(Cursor c) {
        if (c != cursor_) {
            cursor_ = c;
            lymac_set_cursor(static_cast<int>(c));
        }
    }

    void Input::set_text_input(const TextInputState &s) {
        if (s == text_) {
            return;
        }
        text_ = s;
        if (key_focus_) {
            lymac_view_set_text_input(key_focus_->view(), s.enabled, s.x, s.y, s.w, s.h);
        }
    }

    void Input::detach(const SurfaceSink *s) {
        if (pointer_focus_ == s) {
            pointer_focus_ = nullptr;
        }
        if (key_focus_ == s) {
            key_focus_ = nullptr;
        }
    }

    void Input::pointer(Surface &s, PointerEvent e) {
        if (e.type == PointerEvent::enter) {
            pointer_focus_ = &s;
            lymac_set_cursor(static_cast<int>(cursor_));
        } else if (e.type == PointerEvent::leave && pointer_focus_ == &s) {
            pointer_focus_ = nullptr;
        } else if (e.type == PointerEvent::press || e.type == PointerEvent::release) {
            pointer_focus_ = &s;
            e.serial = ++serial_;
        }
        s.on_pointer(e);
    }

    void Input::key(Surface &s, KeyEvent e) {
        e.mods = mods_;
        e.serial = ++serial_;
        s.on_key(e);
    }

    void Input::text(Surface &s, const TextInputEvent &e) {
        s.on_text_input(e);
    }

    void Input::focus(Surface &s, bool focused) {
        if (focused) {
            key_focus_ = &s;
            lymac_view_set_text_input(s.view(), text_.enabled, text_.x, text_.y, text_.w, text_.h);
        } else if (key_focus_ == &s) {
            key_focus_ = nullptr;
        }
        s.on_keyboard_focus(focused);
    }

} // namespace lyren::wl
