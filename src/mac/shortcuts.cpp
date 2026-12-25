// Global shortcuts come from the XDG portal on Linux; macOS has no portal, so the feature reports itself unavailable.
#include "sys/portal_shortcuts.hpp"

namespace lyren {

    std::unique_ptr<GlobalShortcuts> GlobalShortcuts::create(Bus &bus, Handlers h) {
        return std::unique_ptr<GlobalShortcuts>(new GlobalShortcuts(bus, std::move(h)));
    }

    GlobalShortcuts::~GlobalShortcuts() = default;

    void GlobalShortcuts::configure() {}

} // namespace lyren
