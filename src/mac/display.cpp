#include "wl/display.hpp"

#include <array>

#include "core/loop.hpp"
#include "mac/cocoa.h"
#include "wl/clipboard.hpp"
#include "wl/input.hpp"

namespace lyren::wl {

    Display::Display(Loop &loop)
    : loop(loop),
      display(reinterpret_cast<wl_display *>(this)),
      input(std::make_unique<Input>(*this)),
      clipboard(std::make_unique<Clipboard>(*this)) {
        lymac_app_init(
            [](void *self) {
                if (auto &fn = static_cast<Display *>(self)->on_terminate) {
                    fn();
                }
            },
            [](void *self) {
                if (auto &fn = static_cast<Display *>(self)->on_reopen) {
                    fn();
                }
            },
            this);
        update_outputs();
        lymac_watch_screens(
            [](void *self) {
                auto *d = static_cast<Display *>(self);
                d->update_outputs();
                if (d->on_outputs_changed) {
                    d->on_outputs_changed();
                }
            },
            this);
    }

    Display::~Display() = default;

    void Display::update_outputs() {
        std::array<lymac_screen, 16> screens;
        const int n = lymac_screens(screens.data(), static_cast<int>(screens.size()));
        outputs_.clear();
        for (int i = 0; i < n; ++i) {
            outputs_.push_back({.output = reinterpret_cast<wl_output *>(static_cast<uintptr_t>(screens[i].id)), .name = screens[i].name, .description = screens[i].name});
        }
    }

    wl_output *Display::find_output(std::string_view name) const {
        for (const auto &o : outputs_) {
            if (!name.empty() && o.name == name) {
                return o.output;
            }
        }
        return nullptr;
    }

} // namespace lyren::wl
