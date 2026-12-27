// macOS has no session bus. Bus stays the handle the shared code checks for desktop integration: get() is non-null,
// and the services behind it (media controls, status item, hot keys, appearance) are native.
#include "sys/bus.hpp"

#include "mac/system.h"

namespace lyren {

    namespace detail {
        void unref_slot(sd_bus_slot *) noexcept {}
    } // namespace detail

    Bus::Bus(Loop &loop)
    : loop_(loop),
      bus_(reinterpret_cast<sd_bus *>(this)) {}

    Bus::~Bus() {
        if (on_scheme_) {
            lymac_watch_appearance(nullptr, nullptr);
        }
    }

    void Bus::arm() {}

    SdBusSlot Bus::watch_owner(std::string_view, std::move_only_function<void(std::string_view, std::string_view)>) {
        return {};
    }

    void Bus::watch_color_scheme(std::move_only_function<void(bool dark)> on_change) {
        on_scheme_ = std::move(on_change);
        if (!on_scheme_) {
            return lymac_watch_appearance(nullptr, nullptr);
        }
        lymac_watch_appearance(
            [](void *self, int dark) {
                auto *bus = static_cast<Bus *>(self);
                bus->on_scheme_(dark != 0);
            },
            this);
    }

} // namespace lyren
