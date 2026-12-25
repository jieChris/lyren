#pragma once
// C interface to the CFRunLoop driver of lyren::Loop (runloop.m, built by Apple Clang).
#ifdef __cplusplus
extern "C" {
#endif

typedef struct lymac_loop lymac_loop;

// ready runs when the kqueue has events; idle runs right before the run loop sleeps. Both run on the creating thread,
// in every run loop mode, so they keep going through window resizing and menu tracking.
lymac_loop *lymac_loop_new(int kq, void (*ready)(void *), void (*idle)(void *), void *ctx);
void lymac_loop_free(lymac_loop *l);
// Runs [NSApp run] when an application was set up on the main thread (lymac_app_* below), else CFRunLoopRun, until
// lymac_loop_stop.
void lymac_loop_run(lymac_loop *l);
void lymac_loop_stop(lymac_loop *l);

// Set by the Cocoa backend so the main loop runs NSApplication's event loop.
extern void (*lymac_app_run)(void);
extern void (*lymac_app_stop)(void);

#ifdef __cplusplus
}
#endif
