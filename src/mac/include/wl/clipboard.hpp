#pragma once
// NSPasteboard, and files dropped on a window (see src/wl/clipboard.hpp).
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace lyren::wl {

    class Display;

    class Clipboard {
    public:
        explicit Clipboard(Display &) {}

        std::move_only_function<void(std::vector<std::string>)> on_drop;

        void set_text(std::string text, uint32_t serial);
        bool set_png(std::string data, uint32_t serial);
        void get_text(std::move_only_function<void(std::string)> fn);
    };

} // namespace lyren::wl
