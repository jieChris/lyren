#import <CoreFoundation/CoreFoundation.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>

#include "runloop.h"

void (*lymac_app_run)(void) = NULL;
void (*lymac_app_stop)(void) = NULL;

struct lymac_loop {
    CFRunLoopRef runloop;
    CFFileDescriptorRef fd;
    CFRunLoopSourceRef source;
    CFRunLoopObserverRef observer;
    void (*ready)(void *);
    void (*idle)(void *);
    void *ctx;
    bool running;
    bool app;
};

static void on_fd(CFFileDescriptorRef fd, CFOptionFlags flags, void *info) {
    (void)flags;
    lymac_loop *l = info;
    l->ready(l->ctx);
    CFFileDescriptorEnableCallBacks(fd, kCFFileDescriptorReadCallBack);
}

static void on_activity(CFRunLoopObserverRef observer, CFRunLoopActivity activity, void *info) {
    (void)observer, (void)activity;
    lymac_loop *l = info;
    l->idle(l->ctx);
}

lymac_loop *lymac_loop_new(int kq, void (*ready)(void *), void (*idle)(void *), void *ctx) {
    lymac_loop *l = calloc(1, sizeof *l);
    l->runloop = (CFRunLoopRef)CFRetain(CFRunLoopGetCurrent());
    l->ready = ready;
    l->idle = idle;
    l->ctx = ctx;
    CFFileDescriptorContext fctx = {.info = l};
    l->fd = CFFileDescriptorCreate(NULL, kq, false, on_fd, &fctx);
    CFFileDescriptorEnableCallBacks(l->fd, kCFFileDescriptorReadCallBack);
    l->source = CFFileDescriptorCreateRunLoopSource(NULL, l->fd, 0);
    CFRunLoopAddSource(l->runloop, l->source, kCFRunLoopCommonModes);
    CFRunLoopObserverContext octx = {.info = l};
    l->observer = CFRunLoopObserverCreate(NULL, kCFRunLoopBeforeWaiting, true, 0, on_activity, &octx);
    CFRunLoopAddObserver(l->runloop, l->observer, kCFRunLoopCommonModes);
    return l;
}

void lymac_loop_free(lymac_loop *l) {
    CFRunLoopRemoveObserver(l->runloop, l->observer, kCFRunLoopCommonModes);
    CFRunLoopObserverInvalidate(l->observer);
    CFRelease(l->observer);
    CFRunLoopRemoveSource(l->runloop, l->source, kCFRunLoopCommonModes);
    CFRelease(l->source);
    CFFileDescriptorInvalidate(l->fd);
    CFRelease(l->fd);
    CFRelease(l->runloop);
    free(l);
}

void lymac_loop_run(lymac_loop *l) {
    l->running = true;
    l->app = lymac_app_run && pthread_main_np();
    if (l->app) {
        lymac_app_run();
        return;
    }
    while (l->running) {
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1e10, false);
    }
}

void lymac_loop_stop(lymac_loop *l) {
    l->running = false;
    if (l->app && lymac_app_stop) {
        lymac_app_stop();
    } else {
        CFRunLoopStop(l->runloop);
    }
}
