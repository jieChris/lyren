#include "wl/display.hpp"

#include <algorithm>
#include <array>

#include "core/i18n.hpp"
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
        const lymac_app_callbacks callbacks{
            .ctx = this,
            .quit =
                [](void *self) {
                    if (auto &fn = static_cast<Display *>(self)->on_terminate) {
                        fn();
                    }
                },
            .reopen =
                [](void *self) {
                    if (auto &fn = static_cast<Display *>(self)->on_reopen) {
                        fn();
                    }
                },
            .settings =
                [](void *self) {
                    if (auto &fn = static_cast<Display *>(self)->on_settings) {
                        fn();
                    }
                },
            .open =
                [](void *self, const char *const *uris, int count) {
                    if (auto &fn = static_cast<Display *>(self)->on_open) {
                        fn({uris, uris + count});
                    }
                },
        };
        lymac_app_init(&callbacks);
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

    void Display::update_menu() {
        // In the order of lymac_menu_*.
        const std::array<std::string, lymac_menu_count> titles{
            std::string(tr("About Lyren")), std::string(tr("Settings...")), std::string(tr("Hide Lyren")), std::string(tr("Hide others")),
            std::string(tr("Show all")),    std::string(tr("Quit Lyren")),  std::string(tr("Window")),     std::string(tr("Minimize")),
            std::string(tr("Zoom")),        std::string(tr("Close window")), std::string(tr("Toggle fullscreen")),
        };
        std::array<const char *, lymac_menu_count> raw;
        std::ranges::transform(titles, raw.begin(), &std::string::c_str);
        lymac_app_menu(raw.data());
    }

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

    std::array<float, 2> Display::notch(wl_output *output) const {
        std::array<float, 2> size;
        lymac_screen_notch(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(output)), &size[0], &size[1]);
        return size;
    }

} // namespace lyren::wl
