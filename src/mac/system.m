#import <AppKit/AppKit.h>
#import <MediaPlayer/MediaPlayer.h>

#include "system.h"

// Appearance.

static void (*appearance_cb)(void *, int);
static void *appearance_ctx;
static id appearance_observer;

static int system_dark(void) {
    NSAppearance *a = NSApp ? NSApp.effectiveAppearance : [NSAppearance currentDrawingAppearance];
    return [[a bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]] isEqualToString:NSAppearanceNameDarkAqua];
}

void lymac_watch_appearance(void (*cb)(void *ctx, int dark), void *ctx) {
    if (appearance_observer) {
        [[NSDistributedNotificationCenter defaultCenter] removeObserver:appearance_observer];
        appearance_observer = nil;
    }
    appearance_cb = cb;
    appearance_ctx = ctx;
    if (!cb) {
        return;
    }
    appearance_observer = [[NSDistributedNotificationCenter defaultCenter] addObserverForName:@"AppleInterfaceThemeChangedNotification"
                                                                                       object:nil
                                                                                        queue:[NSOperationQueue mainQueue]
                                                                                   usingBlock:^(NSNotification *note) {
                                                                                     (void)note;
                                                                                     // The app's effective appearance follows a moment later.
                                                                                     dispatch_async(dispatch_get_main_queue(), ^{
                                                                                       if (appearance_cb) {
                                                                                           appearance_cb(appearance_ctx, system_dark());
                                                                                       }
                                                                                     });
                                                                                   }];
    cb(ctx, system_dark());
}

// Now Playing.

static void (*media_cb)(void *, int, double);
static void *media_ctx;

static MPRemoteCommandHandlerStatus media_command(int command, double value) {
    if (!media_cb) {
        return MPRemoteCommandHandlerStatusCommandFailed;
    }
    media_cb(media_ctx, command, value);
    return MPRemoteCommandHandlerStatusSuccess;
}

void lymac_media_start(void (*cb)(void *ctx, int command, double value), void *ctx) {
    media_cb = cb;
    media_ctx = ctx;
    MPRemoteCommandCenter *c = [MPRemoteCommandCenter sharedCommandCenter];
    [c.playCommand addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent *e) {
      (void)e;
      return media_command(lymac_cmd_play, 0);
    }];
    [c.pauseCommand addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent *e) {
      (void)e;
      return media_command(lymac_cmd_pause, 0);
    }];
    [c.togglePlayPauseCommand addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent *e) {
      (void)e;
      return media_command(lymac_cmd_toggle, 0);
    }];
    [c.stopCommand addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent *e) {
      (void)e;
      return media_command(lymac_cmd_stop, 0);
    }];
    [c.nextTrackCommand addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent *e) {
      (void)e;
      return media_command(lymac_cmd_next, 0);
    }];
    [c.previousTrackCommand addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent *e) {
      (void)e;
      return media_command(lymac_cmd_previous, 0);
    }];
    [c.changePlaybackPositionCommand addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent *e) {
      return media_command(lymac_cmd_seek, ((MPChangePlaybackPositionCommandEvent *)e).positionTime);
    }];
}

void lymac_media_update(const lymac_now_playing *s) {
    MPNowPlayingInfoCenter *center = [MPNowPlayingInfoCenter defaultCenter];
    MPRemoteCommandCenter *c = [MPRemoteCommandCenter sharedCommandCenter];
    c.nextTrackCommand.enabled = s->can_next != 0;
    c.previousTrackCommand.enabled = s->can_prev != 0;
    c.changePlaybackPositionCommand.enabled = s->can_seek != 0;
    if (s->playing == 0) {
        center.nowPlayingInfo = nil;
        center.playbackState = MPNowPlayingPlaybackStateStopped;
        return;
    }
    NSMutableDictionary *info = [center.nowPlayingInfo mutableCopy] ?: [NSMutableDictionary dictionary];
    info[MPMediaItemPropertyTitle] = @(s->title);
    info[MPMediaItemPropertyArtist] = @(s->artist);
    info[MPMediaItemPropertyAlbumTitle] = @(s->album);
    info[MPMediaItemPropertyPlaybackDuration] = @(s->duration);
    info[MPNowPlayingInfoPropertyElapsedPlaybackTime] = @(s->position);
    info[MPNowPlayingInfoPropertyPlaybackRate] = @(s->rate);
    info[MPNowPlayingInfoPropertyMediaType] = @(MPNowPlayingInfoMediaTypeAudio);
    center.nowPlayingInfo = info;
    center.playbackState = s->playing == 1 ? MPNowPlayingPlaybackStatePlaying : MPNowPlayingPlaybackStatePaused;
}

void lymac_media_artwork(const uint8_t *encoded, size_t size) {
    MPNowPlayingInfoCenter *center = [MPNowPlayingInfoCenter defaultCenter];
    NSMutableDictionary *info = [center.nowPlayingInfo mutableCopy];
    if (!info) {
        return;
    }
    NSImage *image = encoded ? [[NSImage alloc] initWithData:[NSData dataWithBytes:encoded length:size]] : nil;
    if (image) {
        info[MPMediaItemPropertyArtwork] = [[MPMediaItemArtwork alloc] initWithBoundsSize:image.size
                                                                           requestHandler:^NSImage *(CGSize sz) {
                                                                             (void)sz;
                                                                             return image;
                                                                           }];
    } else {
        [info removeObjectForKey:MPMediaItemPropertyArtwork];
    }
    center.nowPlayingInfo = info;
}

void lymac_media_stop(void) {
    media_cb = NULL;
    [MPNowPlayingInfoCenter defaultCenter].nowPlayingInfo = nil;
}

// Status item.

@interface LyrenStatusTarget : NSObject
@property(nonatomic) void (*cb)(void *, int, int, int);
@property(nonatomic) void (*scroll)(void *, double);
@property(nonatomic) void *ctx;
@end

@implementation LyrenStatusTarget
- (void)clicked:(id)sender {
    (void)sender;
    NSEvent *e = NSApp.currentEvent;
    int click = e.type == NSEventTypeRightMouseUp || e.type == NSEventTypeRightMouseDown || (e.modifierFlags & NSEventModifierFlagControl) ? 1
                : e.type == NSEventTypeOtherMouseUp                                                                                  ? 2
                                                                                                                                     : 0;
    // Screen point with the origin at the top-left of the screen holding the status item.
    NSPoint p = [NSEvent mouseLocation];
    NSScreen *screen = NSScreen.mainScreen;
    for (NSScreen *s in NSScreen.screens) {
        if (NSPointInRect(p, s.frame)) {
            screen = s;
        }
    }
    const NSRect f = screen.frame;
    self.cb(self.ctx, click, (int)(p.x - f.origin.x), (int)(NSMaxY(f) - p.y));
}
@end

static NSStatusItem *status_item;
static LyrenStatusTarget *status_target;
static id status_scroll_monitor;

void lymac_status_start(const uint8_t *rgba, int width, int height, void (*cb)(void *ctx, int click, int x, int y), void (*scroll)(void *ctx, double dy),
                        void *ctx) {
    status_target = [LyrenStatusTarget new];
    status_target.cb = cb;
    status_target.scroll = scroll;
    status_target.ctx = ctx;
    status_item = [[NSStatusBar systemStatusBar] statusItemWithLength:NSSquareStatusItemLength];
    NSStatusBarButton *button = status_item.button;
    if (rgba && width > 0 && height > 0) {
        NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
                                                                        pixelsWide:width
                                                                        pixelsHigh:height
                                                                     bitsPerSample:8
                                                                   samplesPerPixel:4
                                                                          hasAlpha:YES
                                                                          isPlanar:NO
                                                                    colorSpaceName:NSDeviceRGBColorSpace
                                                                      bitmapFormat:NSBitmapFormatAlphaNonpremultiplied
                                                                       bytesPerRow:width * 4
                                                                      bitsPerPixel:32];
        memcpy(rep.bitmapData, rgba, (size_t)width * height * 4);
        NSImage *image = [[NSImage alloc] initWithSize:NSMakeSize(18, 18)];
        [image addRepresentation:rep];
        image.template = YES; // tinted for the menu bar's light or dark look
        button.image = image;
    } else {
        button.title = @"♪";
    }
    button.target = status_target;
    button.action = @selector(clicked:);
    [button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp | NSEventMaskOtherMouseUp];
    status_scroll_monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskScrollWheel
                                                                  handler:^NSEvent *(NSEvent *e) {
                                                                    if (e.window == status_item.button.window && e.scrollingDeltaY != 0) {
                                                                        status_target.scroll(status_target.ctx, e.scrollingDeltaY);
                                                                        return nil;
                                                                    }
                                                                    return e;
                                                                  }];
}

void lymac_status_tooltip(const char *text) {
    status_item.button.toolTip = @(text);
}

void lymac_status_stop(void) {
    if (status_scroll_monitor) {
        [NSEvent removeMonitor:status_scroll_monitor];
        status_scroll_monitor = nil;
    }
    if (status_item) {
        [[NSStatusBar systemStatusBar] removeStatusItem:status_item];
        status_item = nil;
    }
    status_target = nil;
}

int lymac_other_instance(void) {
    NSString *identifier = NSBundle.mainBundle.bundleIdentifier;
    if (!identifier) {
        return 0;
    }
    for (NSRunningApplication *app in [NSRunningApplication runningApplicationsWithBundleIdentifier:identifier]) {
        if (app.processIdentifier != getpid()) {
            return 1;
        }
    }
    return 0;
}
