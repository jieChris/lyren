// What the shared code calls for GNOME, which draws the desktop lyrics itself. A Mac has a panel for them, so neither
// object is ever made.
#include <chrono>

#include "sys/gnome_extension.hpp"
#include "sys/lyrics_bus.hpp"

namespace lyren {

    int64_t monotonic_us_now() {
        return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    std::unique_ptr<LyricsBus> LyricsBus::create(Bus &, Handlers) {
        return nullptr;
    }
    void LyricsBus::update(const LyricsBusState &, std::span<const LyricLine>) {}
    void LyricsBus::sync_clock(const LyricsClock &) {}
    void LyricsBus::check_clock(const LyricsClock &) {}

    std::unique_ptr<GnomeExtension> GnomeExtension::create(Bus &, Handlers, std::filesystem::path, std::string) {
        return nullptr;
    }
    void GnomeExtension::install() {}
    void GnomeExtension::set_enabled(bool) {}
    void GnomeExtension::uninstall() {}
    void GnomeExtension::uninstall_sync(Bus &, std::string_view) {}

} // namespace lyren
