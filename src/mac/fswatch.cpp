#include "mac/fswatch.hpp"

#include "mac/fswatch.h"

namespace lyren::mac {

    FsWatch::FsWatch(Loop &loop, std::span<const std::string> paths, std::move_only_function<void(std::span<const Event>)> on_events)
    : shared_(std::make_shared<Shared>(loop, std::move(on_events))),
      ctx_(std::make_unique<std::shared_ptr<Shared>>(shared_)) {
        std::vector<const char *> raw;
        raw.reserve(paths.size());
        for (const auto &p : paths) {
            raw.push_back(p.c_str());
        }
        auto cb = [](void *ctx, int count, const char *const *paths, const unsigned *flags) {
            std::vector<Event> batch;
            batch.reserve(static_cast<size_t>(count));
            for (int i = 0; i < count; ++i) {
                batch.push_back({.path = paths[i], .dir = (flags[i] & lymac_fs_dir) != 0, .removed = (flags[i] & lymac_fs_removed) != 0, .rescan = (flags[i] & lymac_fs_rescan) != 0});
            }
            std::shared_ptr<Shared> shared = *static_cast<std::shared_ptr<Shared> *>(ctx);
            shared->loop.post([shared, batch = std::move(batch)] {
                if (shared->alive) {
                    shared->on_events(batch);
                }
            });
        };
        stream_ = lymac_fswatch_new(raw.data(), static_cast<int>(raw.size()), 0.1, cb, ctx_.get());
    }

    FsWatch::~FsWatch() {
        lymac_fswatch_free(stream_);
        shared_->alive = false;
    }

} // namespace lyren::mac
