#pragma once
// The Cocoa application, its screens and the seat (see src/wl/display.hpp).
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "wl/protocols.hpp"

namespace lyren {
    class Loop;
}

namespace lyren::wl {

    class Input;
    class Clipboard;

    struct OutputInfo {
        wl_output *output = nullptr; // the CGDirectDisplayID
        std::string name;            // the screen's name, as persisted in config
        std::string description;
    };

    class Display {
    public:
        explicit Display(Loop &loop);
        ~Display();
        Display(const Display &) = delete;
        Display &operator=(const Display &) = delete;

        const std::vector<OutputInfo> &outputs() const {
            return outputs_;
        }
        wl_output *find_output(std::string_view name) const;
        // The width and height of the output's notch, 0 by 0 without one.
        std::array<float, 2> notch(wl_output *output) const;

        std::move_only_function<void()> on_outputs_changed;
        std::move_only_function<void()> on_reopen;    // the Dock icon was clicked
        std::move_only_function<void()> on_terminate; // ⌘Q, Dock Quit or logout: save now, the process ends next
        std::move_only_function<void()> on_settings;  // ⌘, or the app menu
        std::move_only_function<void(std::vector<std::string> uris)> on_open; // from Finder, or dropped on the Dock icon

        // Builds the menu bar in the interface language.
        void update_menu();

        Loop &loop;
        wl_display *display = nullptr; // non-null, for the renderer's create_target()
        bool layer_shell = true;       // overlay panels are always available

        std::unique_ptr<Input> input;
        std::unique_ptr<Clipboard> clipboard;

        void update_outputs();

    private:
        std::vector<OutputInfo> outputs_;
    };

} // namespace lyren::wl
