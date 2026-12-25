#include "wl/clipboard.hpp"

#include <cstdlib>

#include "mac/cocoa.h"

namespace lyren::wl {

    void Clipboard::set_text(std::string text, uint32_t) {
        lymac_clipboard_set(text.data(), text.size(), 0);
    }

    bool Clipboard::set_png(std::string data, uint32_t) {
        lymac_clipboard_set(data.data(), data.size(), 1);
        return true;
    }

    void Clipboard::get_text(std::move_only_function<void(std::string)> fn) {
        char *s = lymac_clipboard_get_text();
        std::string text = s ? s : "";
        std::free(s);
        fn(std::move(text));
    }

} // namespace lyren::wl
