// Global shortcuts on macOS: system hot keys, bound to the global_* bindings.
#include "ui/shortcuts.hpp"

#include <array>

#include "mac/cocoa.h"
#include "sys/portal_shortcuts.hpp"

namespace lyren {

    std::unique_ptr<GlobalShortcuts> GlobalShortcuts::create(Bus &bus, Handlers h) {
        return std::unique_ptr<GlobalShortcuts>(new GlobalShortcuts(bus, std::move(h)));
    }

    GlobalShortcuts::~GlobalShortcuts() {
        bind(nullptr);
    }

    void GlobalShortcuts::bind(const ShortcutMap *map) {
        using enum ShortcutAction;
        // In the order of lymac_hot_*.
        constexpr std::array<ShortcutAction, lymac_hot_count> actions{global_play_pause, global_previous, global_next, global_desktop_lyrics};
        std::array<lymac_hot_key, lymac_hot_count> keys{};
        for (size_t i = 0; map && i < keys.size(); ++i) {
            // A bare letter would no longer type in any app.
            if (const auto &key = map->binding(actions[i]).key; key && !is_single_key(*key)) {
                keys[i] = {.keysym = key->keysym, .mods = key->mods};
            }
        }
        lymac_hot_keys(
            keys.data(),
            [](void *self, int which) {
                auto &h = static_cast<GlobalShortcuts *>(self)->h_;
                switch (which) {
                    case lymac_hot_play_pause:
                        return h.toggle();
                    case lymac_hot_previous:
                        return h.previous();
                    case lymac_hot_next:
                        return h.next();
                    default:
                        return h.toggle_lyrics();
                }
            },
            this);
    }

} // namespace lyren
