// MPRIS on macOS: Now Playing in Control Center and the media keys, through MPNowPlayingInfoCenter.
#include "sys/mpris.hpp"

#include "mac/system.h"

namespace lyren {

    std::unique_ptr<Mpris> Mpris::create(Bus &bus, Handlers h) {
        std::unique_ptr<Mpris> m(new Mpris(bus, std::move(h)));
        lymac_media_start(
            [](void *self, int command, double value) {
                auto &h = static_cast<Mpris *>(self)->h_;
                switch (command) {
                    case lymac_cmd_play:
                        return h.play();
                    case lymac_cmd_pause:
                        return h.pause();
                    case lymac_cmd_toggle:
                        return h.toggle();
                    case lymac_cmd_stop:
                        return h.stop();
                    case lymac_cmd_next:
                        return h.next();
                    case lymac_cmd_previous:
                        return h.previous();
                    case lymac_cmd_seek:
                        return h.seek(value);
                    default:
                        return;
                }
            },
            m.get());
        return m;
    }

    void Mpris::update(const MprisState &s) {
        const bool track_changed = s.track != state_.track || s.title != state_.title;
        state_ = s;
        using S = MprisState::Status;
        const lymac_now_playing np{
            .title = state_.title.c_str(),
            .artist = state_.artist.c_str(),
            .album = state_.album.c_str(),
            .duration = state_.length,
            .position = h_.position ? h_.position() : 0,
            .rate = state_.status == S::playing ? state_.rate : 0,
            .playing = state_.status == S::playing ? 1 : state_.status == S::paused ? 2 : 0,
            .can_next = state_.can_next,
            .can_prev = state_.can_prev,
            .can_seek = state_.can_seek,
        };
        lymac_media_update(&np);
        if (track_changed) {
            lymac_media_artwork(nullptr, 0);
        }
    }

    void Mpris::seeked(double) {
        update(state_);
    }

    bool send_remote_command(Bus &, RemoteCommand) {
        return false;
    }

    bool hand_over_to_running(Bus &, std::span<const std::string>) {
        return false;
    }

    bool instance_running(Bus &) {
        return lymac_other_instance() != 0;
    }

} // namespace lyren
