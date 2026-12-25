// Global shortcuts come from the XDG portal on Linux; macOS has none, so there is nothing to show or configure.
#include "sys/portal_shortcuts.hpp"

namespace lyren {

    std::unique_ptr<GlobalShortcuts> GlobalShortcuts::create(Bus &, Handlers) {
        return nullptr;
    }

    GlobalShortcuts::~GlobalShortcuts() = default;

    void GlobalShortcuts::configure() {}

} // namespace lyren
