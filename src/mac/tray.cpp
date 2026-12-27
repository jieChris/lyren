// The tray on macOS: a menu bar status item.
#include "sys/tray.hpp"

#include "mac/system.h"
#include "text/icons.hpp"

namespace lyren {

    // The menu bar takes a template image, so only the mark of assets/lyren.svg, without its tile.
    constexpr std::string_view status_svg = R"(<svg xmlns="http://www.w3.org/2000/svg" width="88" height="88" viewBox="20 20 88 88"><g fill="#000">
<path d="M 26.5 29.25 A 7.25 7.25 0 0 1 41.0 29.25 L 41.0 68 A 23.0 23.0 0 1 0 84.31 57.20 A 7.25 7.25 0 0 1 97.11 50.40 A 37.5 37.5 0 1 1 26.5 68 Z"/>
<circle cx="64" cy="68" r="11.5"/></g></svg>)";

    std::unique_ptr<Tray> Tray::create(Bus &bus, Handlers h, Pixmap, bool expose_menu) {
        constexpr int size = 36; // 18 pt at 2x
        Pixmap icon{.width = size, .height = size};
        text::rasterize_svg_argb(status_svg, size, icon.argb);
        std::unique_ptr<Tray> t(new Tray(bus, std::move(h), std::move(icon), expose_menu));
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

    void Tray::set_menu_state(MenuState) {} // a click opens Lyren's own menu

    void Tray::register_with_watcher() {}

} // namespace lyren
