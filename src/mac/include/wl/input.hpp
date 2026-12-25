#pragma once
// The macOS input types and seat, mirroring src/wl/input.hpp. Keys carry xkb keysyms so the shared UI code and its
// shortcuts need no platform cases; Command reports as mod_ctrl and Control as mod_super, so Ctrl+C means ⌘C.
#include <xkbcommon/xkbcommon.h>

#include <cstdint>
#include <string>

#include "wl/protocols.hpp"

namespace lyren::wl {

    class Display;

    enum class Cursor : uint32_t {
        hidden,
        arrow,
        pointer,
        text,
        grabbing,
        n_resize,
        s_resize,
        e_resize,
        w_resize,
        ne_resize,
        nw_resize,
        se_resize,
        sw_resize,
    };

    constexpr uint32_t mod_shift = 1, mod_ctrl = 2, mod_alt = 4, mod_super = 8;

    struct PointerEvent {
        enum Type {
            enter,
            leave,
            motion,
            press,
            release,
            scroll
        } type;
        float x = 0, y = 0; // surface-local logical coordinates
        uint32_t button = 0;
        uint32_t serial = 0;
        uint32_t time = 0;
        float dx = 0, dy = 0; // scroll distance in logical pixels
        bool wheel = false;   // mouse wheel notches rather than touchpad motion
        bool stop = false;    // touchpad fingers lifted
    };

    struct KeyEvent {
        uint32_t keysym = 0;
        std::string text; // UTF-8 the key produces; empty for control keys
        uint32_t mods = 0;
        bool pressed = false;
        bool repeat = false;
        uint32_t serial = 0;
    };

    // One batch from the input method.
    struct TextInputEvent {
        std::string preedit;
        int preedit_cursor = -1; // byte offset in preedit, -1 hides the cursor
        std::string commit;
        uint32_t delete_before = 0, delete_after = 0;
    };

    // What the focused text field tells the input method. The caret is surface-local; cursor and anchor are byte
    // offsets into surrounding.
    struct TextInputState {
        bool enabled = false;
        int x = 0, y = 0, w = 0, h = 0;
        std::string surrounding;
        int cursor = 0, anchor = 0;
        bool operator==(const TextInputState &) const = default;
    };

    class SurfaceSink {
    public:
        virtual ~SurfaceSink() = default;
        virtual void on_pointer(const PointerEvent &) = 0;
        virtual void on_key(const KeyEvent &) {}
        virtual void on_keyboard_focus(bool) {}
        virtual void on_text_input(const TextInputEvent &) {}
    };

    class Surface;

    class Input {
    public:
        explicit Input(Display &display)
        : display_(display) {}

        void set_cursor(Cursor c);
        void set_text_input(const TextInputState &s);
        void detach(const SurfaceSink *s);
        uint32_t serial() const {
            return serial_;
        }
        const SurfaceSink *pointer_focus() const {
            return pointer_focus_;
        }
        uint32_t mods() const {
            return mods_;
        }

        // Backend plumbing (called by the surfaces' Cocoa callbacks).
        void pointer(Surface &s, PointerEvent e);
        void key(Surface &s, KeyEvent e);
        void text(Surface &s, const TextInputEvent &e);
        void focus(Surface &s, bool focused);
        void set_mods(uint32_t mods) {
            mods_ = mods;
        }

    private:
        Display &display_;
        SurfaceSink *pointer_focus_ = nullptr;
        Surface *key_focus_ = nullptr;
        Cursor cursor_ = Cursor::arrow;
        TextInputState text_;
        uint32_t serial_ = 0, mods_ = 0;
    };

} // namespace lyren::wl
