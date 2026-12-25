#pragma once
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "core/loop.hpp"

struct lymac_fswatch;

namespace lyren::mac {

    // Recursive FSEvents watch of existing directories; batches arrive on the loop thread.
    class FsWatch {
    public:
        struct Event {
            std::string path;
            bool dir = false, removed = false, rescan = false;
        };

        FsWatch(Loop &loop, std::span<const std::string> paths, std::move_only_function<void(std::span<const Event>)> on_events);
        ~FsWatch();
        FsWatch(const FsWatch &) = delete;
        FsWatch &operator=(const FsWatch &) = delete;

        bool ok() const {
            return stream_ != nullptr;
        }

    private:
        struct Shared {
            Loop &loop;
            std::move_only_function<void(std::span<const Event>)> on_events;
            bool alive = true; // loop thread only
        };
        std::shared_ptr<Shared> shared_;
        std::unique_ptr<std::shared_ptr<Shared>> ctx_; // owned by the FSEvents callback until the stream is freed
        lymac_fswatch *stream_ = nullptr;
    };

} // namespace lyren::mac
