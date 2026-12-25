#import <CoreServices/CoreServices.h>
#include <dispatch/dispatch.h>
#include <stdbool.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>

#include "fswatch.h"

struct lymac_fswatch {
    FSEventStreamRef stream;
    dispatch_queue_t queue;
    void (*cb)(void *, int, const char *const *, const unsigned *);
    void *ctx;
    struct timespec start;
};

// FSEvents still delivers changes made just before the stream started; a path untouched since then is one of those.
static bool predates(const lymac_fswatch *w, const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) {
        return false;
    }
    const struct timespec *a = &st.st_mtimespec, *b = &st.st_ctimespec, *s = &w->start;
    const bool m = a->tv_sec < s->tv_sec || (a->tv_sec == s->tv_sec && a->tv_nsec < s->tv_nsec);
    const bool c = b->tv_sec < s->tv_sec || (b->tv_sec == s->tv_sec && b->tv_nsec < s->tv_nsec);
    return m && c;
}

static void on_events(ConstFSEventStreamRef stream, void *info, size_t count, void *paths, const FSEventStreamEventFlags *flags,
                      const FSEventStreamEventId *ids) {
    (void)stream, (void)ids;
    lymac_fswatch *w = info;
    const char **list = calloc(count ? count : 1, sizeof *list);
    unsigned *out = calloc(count ? count : 1, sizeof *out);
    size_t n = 0;
    for (size_t i = 0; i < count; ++i) {
        const FSEventStreamEventFlags f = flags[i];
        const char *path = ((const char *const *)paths)[i];
        if (!(f & (kFSEventStreamEventFlagMustScanSubDirs | kFSEventStreamEventFlagRootChanged | kFSEventStreamEventFlagItemRemoved |
                   kFSEventStreamEventFlagItemRenamed)) &&
            predates(w, path)) {
            continue;
        }
        list[n] = path;
        out[n++] = ((f & kFSEventStreamEventFlagItemIsDir) ? lymac_fs_dir : 0) |
                 ((f & (kFSEventStreamEventFlagItemRemoved | kFSEventStreamEventFlagItemRenamed | kFSEventStreamEventFlagRootChanged)) ? lymac_fs_removed : 0) |
                 ((f & (kFSEventStreamEventFlagMustScanSubDirs | kFSEventStreamEventFlagRootChanged | kFSEventStreamEventFlagKernelDropped |
                        kFSEventStreamEventFlagUserDropped))
                      ? lymac_fs_rescan
                      : 0);
    }
    if (n > 0) {
        w->cb(w->ctx, (int)n, list, out);
    }
    free(list);
    free(out);
}

lymac_fswatch *lymac_fswatch_new(const char *const *paths, int count, double latency,
                                 void (*cb)(void *ctx, int count, const char *const *paths, const unsigned *flags), void *ctx) {
    CFMutableArrayRef list = CFArrayCreateMutable(NULL, count, &kCFTypeArrayCallBacks);
    for (int i = 0; i < count; ++i) {
        CFStringRef s = CFStringCreateWithFileSystemRepresentation(NULL, paths[i]);
        CFArrayAppendValue(list, s);
        CFRelease(s);
    }
    lymac_fswatch *w = calloc(1, sizeof *w);
    clock_gettime(CLOCK_REALTIME, &w->start);
    w->cb = cb;
    w->ctx = ctx;
    FSEventStreamContext context = {.info = w};
    w->stream = FSEventStreamCreate(NULL, on_events, &context, list, kFSEventStreamEventIdSinceNow, latency,
                                    kFSEventStreamCreateFlagFileEvents | kFSEventStreamCreateFlagWatchRoot | kFSEventStreamCreateFlagNoDefer);
    CFRelease(list);
    if (!w->stream) {
        free(w);
        return NULL;
    }
    w->queue = dispatch_queue_create("lyren.fswatch", DISPATCH_QUEUE_SERIAL);
    FSEventStreamSetDispatchQueue(w->stream, w->queue);
    if (!FSEventStreamStart(w->stream)) {
        lymac_fswatch_free(w);
        return NULL;
    }
    return w;
}

void lymac_fswatch_free(lymac_fswatch *w) {
    if (!w) {
        return;
    }
    FSEventStreamStop(w->stream);
    FSEventStreamInvalidate(w->stream);
    dispatch_sync(w->queue, ^{
                  });
    FSEventStreamRelease(w->stream);
    free(w);
}
