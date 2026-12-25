// lyren::Loop on kqueue. The kqueue descriptor is a source of the thread's CFRunLoop, so the loop runs inside
// NSApplication's event loop and its modal tracking (live resize, menus) instead of beside it.
#include <fcntl.h>
#include <sys/event.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>

#include "core/log.hpp"
#include "core/loop.hpp"
#include "mac/runloop.h"

namespace lyren {

    namespace {
        constexpr uintptr_t wake_ident = 1, timer_ident = 2;

        void change(int kq, uintptr_t ident, int16_t filter, uint16_t flags, uint32_t fflags = 0, intptr_t data = 0) {
            struct kevent ev;
            EV_SET(&ev, ident, filter, flags, fflags, data, nullptr);
            kevent(kq, &ev, 1, nullptr, 0, nullptr);
        }

        void set_filters(int kq, int fd, uint32_t events) {
            change(kq, static_cast<uintptr_t>(fd), EVFILT_READ, (events & EPOLLIN) ? EV_ADD : EV_DELETE);
            change(kq, static_cast<uintptr_t>(fd), EVFILT_WRITE, (events & EPOLLOUT) ? EV_ADD : EV_DELETE);
        }
    } // namespace

    struct LoopDriver {
        static void ready(void *self) {
            auto *l = static_cast<Loop *>(self);
            if (l->depth_ == 0) {
                l->dispatch_ready();
            }
        }
        static void idle(void *self) {
            auto *l = static_cast<Loop *>(self);
            if (l->depth_ == 0) {
                l->before_wait();
            }
        }
    };

    Loop::Loop()
    : kq_(kqueue()) {
        if (kq_ < 0) {
            log::error("loop init failed: {}", std::strerror(errno));
            std::exit(1);
        }
        fcntl(kq_, F_SETFD, FD_CLOEXEC);
        change(kq_, wake_ident, EVFILT_USER, EV_ADD | EV_CLEAR);
        driver_ = lymac_loop_new(kq_, &LoopDriver::ready, &LoopDriver::idle, this);
    }

    Loop::~Loop() {
        lymac_loop_free(driver_);
        close(kq_);
    }

    void Loop::watch(int fd, uint32_t events, FdHandler fn) {
        set_filters(kq_, fd, events);
        auto it = watches_.find(fd);
        if (it != watches_.end()) {
            if (depth_ > 0) {
                dead_watches_.push_back(std::move(it->second));
            }
            it->second = std::make_unique<FdHandler>(std::move(fn));
        } else {
            watches_.emplace(fd, std::make_unique<FdHandler>(std::move(fn)));
        }
    }

    void Loop::modify_watch(int fd, uint32_t events) {
        if (watches_.contains(fd)) {
            set_filters(kq_, fd, events);
        }
    }

    void Loop::unwatch(int fd) {
        if (fd != hook_.fd) {
            set_filters(kq_, fd, 0);
        }
        if (auto it = watches_.find(fd); it != watches_.end()) {
            if (depth_ > 0) {
                dead_watches_.push_back(std::move(it->second));
            }
            watches_.erase(it);
        }
        for (auto &e : events_) {
            if ((e.filter == EVFILT_READ || e.filter == EVFILT_WRITE) && e.ident == static_cast<uintptr_t>(fd)) {
                e.filter = 0;
            }
        }
    }

    void Loop::arm_timer() {
        prune_timers();
        const Clock::time_point next = timer_heap_.empty() ? Clock::time_point::max() : timer_heap_.front().when;
        if (next == armed_deadline_) {
            return;
        }
        armed_deadline_ = next;
        if (next == Clock::time_point::max()) {
            change(kq_, timer_ident, EVFILT_TIMER, EV_DELETE);
            return;
        }
        const auto ns = std::max<int64_t>(1, std::chrono::duration_cast<std::chrono::nanoseconds>(next - Clock::now()).count());
        change(kq_, timer_ident, EVFILT_TIMER, EV_ADD | EV_ONESHOT, NOTE_NSECONDS, static_cast<intptr_t>(ns));
    }

    void Loop::post(std::move_only_function<void() &> fn) {
        bool wake;
        {
            std::lock_guard lock(post_mutex_);
            wake = posted_.empty();
            posted_.push_back(std::move(fn));
        }
        if (wake) {
            change(kq_, wake_ident, EVFILT_USER, 0, NOTE_TRIGGER);
        }
    }

    void Loop::set_poll_hook(PollHook hook) {
        if (hook_.fd >= 0) {
            set_filters(kq_, hook_.fd, 0);
        }
        hook_ = std::move(hook);
        hook_write_ = hook_armed_ = false;
        if (hook_.fd >= 0) {
            set_filters(kq_, hook_.fd, EPOLLIN);
        }
    }

    void Loop::set_poll_hook_write(bool want_write) {
        if (hook_.fd < 0 || hook_write_ == want_write) {
            return;
        }
        hook_write_ = want_write;
        set_filters(kq_, hook_.fd, EPOLLIN | (want_write ? EPOLLOUT : 0u));
    }

    void Loop::run_deferred() {
        while (!deferred_.empty()) {
            deferred_scratch_.clear();
            deferred_scratch_.swap(deferred_);
            for (auto &fn : deferred_scratch_) {
                fn();
            }
            deferred_scratch_.clear();
        }
    }

    void Loop::before_wait() {
        ++depth_;
        run_deferred();
        if (running_ && hook_.fd >= 0 && !hook_armed_) {
            hook_armed_ = true;
            if (hook_.before) {
                hook_.before();
                run_deferred();
            }
        }
        --depth_;
        if (!running_) {
            return;
        }
        arm_timer();
    }

    void Loop::dispatch_ready() {
        ++depth_;
        const timespec zero{};
        const int n = kevent(kq_, nullptr, 0, events_.data(), static_cast<int>(events_.size()), &zero);
        if (hook_armed_ && hook_.after) {
            bool readable = false;
            for (int i = 0; i < n; ++i) {
                readable |= events_[i].filter == EVFILT_READ && events_[i].ident == static_cast<uintptr_t>(hook_.fd);
            }
            hook_armed_ = false;
            hook_.after(readable);
        }
        for (int i = 0; i < n; ++i) {
            const struct kevent &e = events_[i];
            if (e.filter == EVFILT_TIMER) {
                armed_deadline_ = Clock::time_point::max();
                run_timers();
            } else if (e.filter == EVFILT_USER) {
                run_posted();
            } else if (e.filter == EVFILT_READ || e.filter == EVFILT_WRITE) {
                uint32_t events = e.filter == EVFILT_READ ? EPOLLIN : EPOLLOUT;
                if (e.flags & EV_EOF) {
                    events |= EPOLLHUP;
                }
                if (e.flags & EV_ERROR) {
                    events |= EPOLLERR;
                }
                if (auto it = watches_.find(static_cast<int>(e.ident)); it != watches_.end()) {
                    (*it->second)(events);
                }
            }
        }
        run_deferred();
        if (--depth_ == 0 && !dead_watches_.empty()) {
            dead_watches_.clear();
        }
        if (running_) {
            arm_timer();
        }
    }

    void Loop::run() {
        running_ = true;
        before_wait();
        if (running_) {
            lymac_loop_run(driver_);
        }
        running_ = false;
        if (hook_armed_ && hook_.after) {
            hook_armed_ = false;
            hook_.after(false);
        }
    }

    void Loop::quit() {
        if (std::exchange(running_, false)) {
            lymac_loop_stop(driver_);
        }
    }

} // namespace lyren
