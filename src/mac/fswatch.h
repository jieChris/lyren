#pragma once
// C interface to FSEvents (fswatch.m).
#ifdef __cplusplus
extern "C" {
#endif

typedef struct lymac_fswatch lymac_fswatch;

enum {
    lymac_fs_dir = 1,      // the path is a directory
    lymac_fs_removed = 2,  // the path itself was removed or renamed away
    lymac_fs_rescan = 4,   // events were coalesced or dropped: rescan everything under the path
};

// Recursively watches the paths (which must exist). cb runs on a private serial queue with one batch of events.
lymac_fswatch *lymac_fswatch_new(const char *const *paths, int count, double latency,
                                 void (*cb)(void *ctx, int count, const char *const *paths, const unsigned *flags), void *ctx);
// Stops the stream; no callback runs after this returns.
void lymac_fswatch_free(lymac_fswatch *w);

#ifdef __cplusplus
}
#endif
