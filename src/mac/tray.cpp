// The tray on macOS: a menu bar status item.
#include "sys/tray.hpp"

#include "mac/system.h"

namespace lyren {

    std::unique_ptr<Tray> Tray::create(Bus &bus, Handlers h, Pixmap icon) {
        std::unique_ptr<Tray> t(new Tray(bus, std::move(h), std::move(icon)));
        std::vector<uint8_t> rgba(t->icon_.argb.size());
        for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
            rgba[i] = t->icon_.argb[i + 1], rgba[i + 1] = t->icon_.argb[i + 2], rgba[i + 2] = t->icon_.argb[i + 3], rgba[i + 3] = t->icon_.argb[i];
        }
        lymac_status_start(
            rgba.empty() ? nullptr : rgba.data(), t->icon_.width, t->icon_.height,
            [](void *self, int click, int x, int y) {
                auto &h = static_cast<Tray *>(self)->h_;
                if (click == 0) {
                    h.activate();
                } else if (click == 1) {
                    h.context_menu(x, y);
                } else {
                    h.toggle();
                }
            },
            [](void *self, double dy) {
                static_cast<Tray *>(self)->h_.scroll(dy > 0 ? 1 : -1, false);
            },
            t.get());
        return t;
    }

    void Tray::set_tooltip(std::string title, std::string subtitle) {
        title_ = std::move(title);
        subtitle_ = std::move(subtitle);
        lymac_status_tooltip((subtitle_.empty() ? title_ : title_ + "\n" + subtitle_).c_str());
    }

    void Tray::register_with_watcher() {}

} // namespace lyren
