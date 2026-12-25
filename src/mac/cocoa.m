#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <Carbon/Carbon.h>
#include <unistd.h>

#include "cocoa.h"
#include "runloop.h"

// Same values as wl::mod_* and the evdev button codes the shared code uses.
enum { mod_shift = 1, mod_ctrl = 2, mod_alt = 4, mod_super = 8 };
enum { btn_left = 0x110, btn_right = 0x111, btn_middle = 0x112, btn_side = 0x113, btn_extra = 0x114 };

static uint32_t mods_of(NSEventModifierFlags f) {
    return ((f & NSEventModifierFlagShift) ? mod_shift : 0) | ((f & NSEventModifierFlagCommand) ? mod_ctrl : 0) |
           ((f & NSEventModifierFlagOption) ? mod_alt : 0) | ((f & NSEventModifierFlagControl) ? mod_super : 0);
}

static uint32_t button_of(NSEvent *e) {
    switch (e.buttonNumber) {
        case 0:
            return (e.modifierFlags & NSEventModifierFlagControl) ? btn_right : btn_left;
        case 1:
            return btn_right;
        case 2:
            return btn_middle;
        case 3:
            return btn_side;
        default:
            return btn_extra;
    }
}

// xkb keysyms: special keys by virtual key code, the rest from the character they type.
static uint32_t keysym_of(NSEvent *e) {
    switch (e.keyCode) {
        case kVK_Return:
            return 0xff0d;
        case kVK_ANSI_KeypadEnter:
            return 0xff8d;
        case kVK_Tab:
            return (e.modifierFlags & NSEventModifierFlagShift) ? 0xfe20 : 0xff09;
        case kVK_Space:
            return 0x20;
        case kVK_Delete:
            return 0xff08;
        case kVK_ForwardDelete:
            return 0xffff;
        case kVK_Escape:
            return 0xff1b;
        case kVK_Home:
            return 0xff50;
        case kVK_End:
            return 0xff57;
        case kVK_PageUp:
            return 0xff55;
        case kVK_PageDown:
            return 0xff56;
        case kVK_LeftArrow:
            return 0xff51;
        case kVK_UpArrow:
            return 0xff52;
        case kVK_RightArrow:
            return 0xff53;
        case kVK_DownArrow:
            return 0xff54;
        case kVK_F1:
            return 0xffbe;
        case kVK_F2:
            return 0xffbf;
        case kVK_F3:
            return 0xffc0;
        case kVK_F4:
            return 0xffc1;
        case kVK_F5:
            return 0xffc2;
        case kVK_F6:
            return 0xffc3;
        case kVK_F7:
            return 0xffc4;
        case kVK_F8:
            return 0xffc5;
        case kVK_F9:
            return 0xffc6;
        case kVK_F10:
            return 0xffc7;
        case kVK_F11:
            return 0xffc8;
        case kVK_F12:
            return 0xffc9;
        default:
            break;
    }
    NSString *chars = e.charactersIgnoringModifiers;
    if (chars.length == 0) {
        return 0;
    }
    UTF32Char cp = 0;
    [chars getBytes:&cp maxLength:sizeof cp usedLength:NULL encoding:NSUTF32LittleEndianStringEncoding options:0 range:NSMakeRange(0, chars.length) remainingRange:NULL];
    if (cp < 0x20 || cp == 0x7f || (cp >= 0xf700 && cp <= 0xf8ff)) {
        return 0;
    }
    return cp < 0x100 ? cp : 0x01000000 | cp;
}

static uint32_t now_ms(NSEvent *e) {
    return (uint32_t)(e.timestamp * 1000.0);
}

// Cursor.

static int current_cursor = 1;
static bool cursor_hidden = false;

static NSCursor *cursor_for(int c) {
    switch (c) {
        case 2:
            return NSCursor.pointingHandCursor;
        case 3:
            return NSCursor.IBeamCursor;
        case 4:
            return NSCursor.closedHandCursor;
        case 5:
        case 6:
            return NSCursor.resizeUpDownCursor;
        case 7:
        case 8:
            return NSCursor.resizeLeftRightCursor;
        default:
            return NSCursor.arrowCursor;
    }
}

static void apply_cursor(void) {
    if ((current_cursor == 0) != cursor_hidden) {
        cursor_hidden = current_cursor == 0;
        if (cursor_hidden) {
            [NSCursor hide];
        } else {
            [NSCursor unhide];
        }
    }
    if (!cursor_hidden) {
        [cursor_for(current_cursor) set];
    }
}

void lymac_set_cursor(int cursor) {
    current_cursor = cursor;
    apply_cursor();
}

// The traffic lights, centred in the app's 48 pt title bar.
static void layout_traffic_lights(NSWindow *w) {
    NSButton *close = [w standardWindowButton:NSWindowCloseButton];
    NSView *container = close.superview.superview;
    if (!container || (w.styleMask & NSWindowStyleMaskFullScreen)) {
        return;
    }
    const CGFloat bar = 48;
    NSRect f = container.frame;
    f.size.height = bar;
    f.origin.y = w.frame.size.height - bar;
    container.frame = f;
    CGFloat x = 20;
    for (NSButton *b in @[ close, [w standardWindowButton:NSWindowMiniaturizeButton], [w standardWindowButton:NSWindowZoomButton] ]) {
        NSRect r = b.frame;
        r.origin = NSMakePoint(x, (bar - r.size.height) / 2);
        b.frame = r;
        x += 20;
    }
}

// The view: a CAMetalLayer, input and the input method.

@interface LyrenView : NSView <NSTextInputClient, NSDraggingDestination>
@end

struct lymac_view {
    lymac_callbacks cb;
    LyrenView *__strong view;
    NSWindow *__strong window;
    id __strong delegate;
    CADisplayLink *__strong link;
    bool frame_wanted;
    // Panels: logical input rectangle (top-left origin) and whether the panel accepts the keyboard.
    NSRect input;
    bool panel, keyboard;
    NSTimer *__strong input_timer;
    // Text input.
    bool text_enabled;
    NSRect caret;
    NSEvent *__strong last_down;
};

@implementation LyrenView {
  @public
    lymac_view *owner;
    NSTrackingArea *tracking;
    NSMutableAttributedString *marked;
    NSRange marked_selection;
    NSEvent *handling;   // the key event being interpreted
    bool handled_text;   // it produced text or a command
    bool was_composing;  // marked text existed before it
}

- (instancetype)initWithOwner:(lymac_view *)o frame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        owner = o;
        marked = [NSMutableAttributedString new];
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawDuringViewResize;
        self.layerContentsPlacement = NSViewLayerContentsPlacementTopLeft;
        [self registerForDraggedTypes:@[ NSPasteboardTypeFileURL, NSPasteboardTypeURL ]];
    }
    return self;
}

- (CALayer *)makeBackingLayer {
    CAMetalLayer *layer = [CAMetalLayer layer];
    layer.opaque = !owner->panel;
    layer.framebufferOnly = NO;
    return layer;
}

- (BOOL)isFlipped {
    return YES;
}
- (BOOL)acceptsFirstResponder {
    return YES;
}
- (BOOL)acceptsFirstMouse:(NSEvent *)e {
    (void)e;
    return YES;
}
- (BOOL)mouseDownCanMoveWindow {
    return NO;
}

- (void)viewDidChangeBackingProperties {
    [super viewDidChangeBackingProperties];
    self.layer.contentsScale = self.window.backingScaleFactor;
    [self report_geometry];
}

- (void)setFrameSize:(NSSize)size {
    [super setFrameSize:size];
    [self report_geometry];
}

- (void)report_geometry {
    if (!owner || !self.window) {
        return;
    }
    self.layer.contentsScale = self.window.backingScaleFactor;
    const NSSize s = self.bounds.size;
    const bool full = (self.window.styleMask & NSWindowStyleMaskFullScreen) != 0;
    owner->cb.geometry(owner->cb.ctx, (int)s.width, (int)s.height, self.window.backingScaleFactor, full, !full && !owner->panel && self.window.isZoomed);
    if (!owner->panel) {
        layout_traffic_lights(self.window);
        // AppKit lays the title bar out again after a resize or a state change; follow it.
        NSWindow *w = self.window;
        dispatch_async(dispatch_get_main_queue(), ^{
          layout_traffic_lights(w);
        });
    }
}

- (void)viewDidEndLiveResize {
    [super viewDidEndLiveResize];
    if (owner && !owner->panel) {
        layout_traffic_lights(self.window);
    }
}

- (void)updateTrackingAreas {
    if (tracking) {
        [self removeTrackingArea:tracking];
    }
    tracking = [[NSTrackingArea alloc] initWithRect:NSZeroRect
                                            options:NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved | NSTrackingCursorUpdate | NSTrackingActiveAlways |
                                                    NSTrackingInVisibleRect
                                              owner:self
                                           userInfo:nil];
    [self addTrackingArea:tracking];
    [super updateTrackingAreas];
}

- (void)cursorUpdate:(NSEvent *)e {
    (void)e;
    apply_cursor();
}

- (void)pointer:(int)type event:(NSEvent *)e {
    if (!owner) {
        return;
    }
    const NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    owner->cb.mods(owner->cb.ctx, mods_of(e.modifierFlags));
    lymac_pointer ev = {.type = type, .x = (float)p.x, .y = (float)p.y, .time = now_ms(e)};
    if (type == lymac_ptr_press || type == lymac_ptr_release) {
        ev.button = button_of(e);
    }
    owner->cb.pointer(owner->cb.ctx, &ev);
}

- (void)mouseEntered:(NSEvent *)e {
    [self pointer:lymac_ptr_enter event:e];
    apply_cursor();
}
- (void)mouseExited:(NSEvent *)e {
    [self pointer:lymac_ptr_leave event:e];
}
- (void)mouseMoved:(NSEvent *)e {
    [self pointer:lymac_ptr_motion event:e];
}
- (void)mouseDragged:(NSEvent *)e {
    [self pointer:lymac_ptr_motion event:e];
}
- (void)rightMouseDragged:(NSEvent *)e {
    [self pointer:lymac_ptr_motion event:e];
}
- (void)otherMouseDragged:(NSEvent *)e {
    [self pointer:lymac_ptr_motion event:e];
}
- (void)mouseDown:(NSEvent *)e {
    if (owner) {
        owner->last_down = e;
    }
    [self pointer:lymac_ptr_motion event:e];
    [self pointer:lymac_ptr_press event:e];
}
- (void)mouseUp:(NSEvent *)e {
    [self pointer:lymac_ptr_release event:e];
}
- (void)rightMouseDown:(NSEvent *)e {
    [self pointer:lymac_ptr_motion event:e];
    [self pointer:lymac_ptr_press event:e];
}
- (void)rightMouseUp:(NSEvent *)e {
    [self pointer:lymac_ptr_release event:e];
}
- (void)otherMouseDown:(NSEvent *)e {
    [self pointer:lymac_ptr_motion event:e];
    [self pointer:lymac_ptr_press event:e];
}
- (void)otherMouseUp:(NSEvent *)e {
    [self pointer:lymac_ptr_release event:e];
}

// Touchpads scroll in points; the shared code adds its own inertia once the fingers lift, so the system's
// momentum events are dropped. Wheels scroll in notches.
- (void)scrollWheel:(NSEvent *)e {
    if (!owner) {
        return;
    }
    if (e.momentumPhase != NSEventPhaseNone) {
        return;
    }
    const NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    owner->cb.mods(owner->cb.ctx, mods_of(e.modifierFlags));
    lymac_pointer ev = {.type = lymac_ptr_scroll, .x = (float)p.x, .y = (float)p.y, .time = now_ms(e)};
    if (e.hasPreciseScrollingDeltas) {
        ev.dx = (float)-e.scrollingDeltaX;
        ev.dy = (float)-e.scrollingDeltaY;
        ev.stop = (e.phase & (NSEventPhaseEnded | NSEventPhaseCancelled)) != 0;
    } else {
        ev.wheel = 1;
        ev.dx = (float)(-e.scrollingDeltaX * 48);
        ev.dy = (float)(-e.scrollingDeltaY * 48);
    }
    if (ev.dx != 0 || ev.dy != 0 || ev.stop) {
        owner->cb.pointer(owner->cb.ctx, &ev);
    }
}

- (void)flagsChanged:(NSEvent *)e {
    if (!owner) {
        return;
    }
    owner->cb.mods(owner->cb.ctx, mods_of(e.modifierFlags));
}

- (void)emitKey:(NSEvent *)e text:(NSString *)text pressed:(int)pressed {
    if (!owner) {
        return;
    }
    owner->cb.mods(owner->cb.ctx, mods_of(e.modifierFlags));
    owner->cb.key(owner->cb.ctx, keysym_of(e), text.length ? text.UTF8String : "", pressed, pressed && e.isARepeat);
}

- (void)keyDown:(NSEvent *)e {
    if (!owner) {
        return;
    }
    const bool command = (e.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl)) != 0;
    if (owner->text_enabled && !command) {
        handling = e;
        handled_text = false;
        was_composing = marked.length > 0;
        [self interpretKeyEvents:@[ e ]];
        handling = nil;
        return;
    }
    NSString *chars = command ? @"" : e.characters;
    if (chars.length == 1 && ([chars characterAtIndex:0] < 0x20 || [chars characterAtIndex:0] == 0x7f || [chars characterAtIndex:0] >= 0xf700)) {
        chars = @"";
    }
    [self emitKey:e text:chars pressed:1];
}

- (void)keyUp:(NSEvent *)e {
    [self emitKey:e text:@"" pressed:0];
}

// ⌘-shortcuts the menu does not take still reach keyDown.
- (BOOL)performKeyEquivalent:(NSEvent *)e {
    if (self.window.firstResponder != self) {
        return NO;
    }
    if ([NSApp.mainMenu performKeyEquivalent:e]) {
        return YES;
    }
    if (e.type == NSEventTypeKeyDown && (e.modifierFlags & NSEventModifierFlagCommand)) {
        [self keyDown:e];
        return YES;
    }
    return NO;
}

- (void)doCommandBySelector:(SEL)selector {
    if (!owner) {
        return;
    }
    (void)selector;
    if (handling) {
        handled_text = true;
        [self emitKey:handling text:@"" pressed:1];
    }
}

static const char *utf8(id string) {
    NSString *s = [string isKindOfClass:[NSAttributedString class]] ? [string string] : string;
    return s.UTF8String ?: "";
}

- (void)insertText:(id)string replacementRange:(NSRange)range {
    if (!owner) {
        return;
    }
    (void)range;
    const bool composed = was_composing || marked.length > 0;
    [marked setAttributedString:[NSAttributedString new]];
    if (handling && !composed && !handled_text) {
        // Plain typing: the key itself carries the text, as on Linux without an input method.
        handled_text = true;
        [self emitKey:handling text:[string isKindOfClass:[NSAttributedString class]] ? [string string] : string pressed:1];
        return;
    }
    owner->cb.text(owner->cb.ctx, "", -1, utf8(string));
}

- (void)setMarkedText:(id)string selectedRange:(NSRange)selected replacementRange:(NSRange)range {
    if (!owner) {
        return;
    }
    (void)range;
    NSAttributedString *a = [string isKindOfClass:[NSAttributedString class]] ? string : [[NSAttributedString alloc] initWithString:string];
    [marked setAttributedString:a];
    marked_selection = selected;
    NSString *before = [a.string substringToIndex:MIN(selected.location, a.length)];
    const int cursor = (int)[before lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    owner->cb.text(owner->cb.ctx, utf8(a), a.length ? cursor : -1, "");
}

- (void)unmarkText {
    if (owner && marked.length) {
        NSString *s = marked.string;
        [marked setAttributedString:[NSAttributedString new]];
        owner->cb.text(owner->cb.ctx, "", -1, s.UTF8String);
    }
}

- (BOOL)hasMarkedText {
    return marked.length > 0;
}
- (NSRange)markedRange {
    return marked.length ? NSMakeRange(0, marked.length) : NSMakeRange(NSNotFound, 0);
}
- (NSRange)selectedRange {
    return marked.length ? marked_selection : NSMakeRange(0, 0);
}
- (NSArray<NSAttributedStringKey> *)validAttributesForMarkedText {
    return @[];
}
- (NSAttributedString *)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)actual {
    (void)range, (void)actual;
    return nil;
}
- (NSUInteger)characterIndexForPoint:(NSPoint)point {
    (void)point;
    return NSNotFound;
}
- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actual {
    (void)range, (void)actual;
    if (!owner) {
        return NSZeroRect;
    }
    const NSRect inWindow = [self convertRect:owner->caret toView:nil];
    return [self.window convertRectToScreen:inWindow];
}

// Dropped files and links.

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)info {
    (void)info;
    return owner && owner->cb.drop ? NSDragOperationCopy : NSDragOperationNone;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)info {
    if (!owner) {
        return NO;
    }
    NSArray<NSURL *> *urls = [info.draggingPasteboard readObjectsForClasses:@[ [NSURL class] ] options:nil];
    if (!urls.count || !owner->cb.drop) {
        return NO;
    }
    const char *list[64];
    int n = 0;
    for (NSURL *u in urls) {
        if (n < 64) {
            list[n++] = u.absoluteString.UTF8String;
        }
    }
    owner->cb.drop(owner->cb.ctx, list, n);
    return YES;
}

- (void)tick:(CADisplayLink *)link {
    link.paused = YES;
    if (owner && owner->frame_wanted) {
        owner->frame_wanted = false;
        owner->cb.frame(owner->cb.ctx);
    }
}
@end

// Windows.

@interface LyrenWindowDelegate : NSObject <NSWindowDelegate>
@end

@implementation LyrenWindowDelegate {
  @public
    lymac_view *owner;
}
- (BOOL)windowShouldClose:(NSWindow *)w {
    (void)w;
    owner->cb.close(owner->cb.ctx);
    return NO;
}
- (void)windowDidBecomeKey:(NSNotification *)n {
    (void)n;
    owner->cb.focus(owner->cb.ctx, 1);
}
- (void)windowDidResignKey:(NSNotification *)n {
    (void)n;
    owner->cb.focus(owner->cb.ctx, 0);
}
- (void)windowDidEnterFullScreen:(NSNotification *)n {
    (void)n;
    [owner->view report_geometry];
}
- (void)windowDidExitFullScreen:(NSNotification *)n {
    (void)n;
    [owner->view report_geometry];
}
- (void)windowDidChangeScreen:(NSNotification *)n {
    (void)n;
    [owner->view report_geometry];
}
@end

@interface LyrenPanel : NSPanel
@property(nonatomic) BOOL keyboard;
@end

@implementation LyrenPanel
- (BOOL)canBecomeKeyWindow {
    return self.keyboard;
}
- (BOOL)canBecomeMainWindow {
    return NO;
}
@end

static lymac_view *view_new(const lymac_callbacks *cb, NSWindow *window, bool panel) {
    lymac_view *o = calloc(1, sizeof *o);
    o->cb = *cb;
    o->panel = panel;
    o->window = window;
    o->view = [[LyrenView alloc] initWithOwner:o frame:window.contentView.bounds];
    o->view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    window.contentView = o->view;
    LyrenWindowDelegate *d = [LyrenWindowDelegate new];
    d->owner = o;
    o->delegate = d;
    window.delegate = d;
    o->link = [o->view displayLinkWithTarget:o->view selector:@selector(tick:)];
    o->link.paused = YES;
    [o->link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    return o;
}

lymac_view *lymac_window_new(const lymac_callbacks *cb, int width, int height) {
    NSWindow *w = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, width, height)
                                              styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable |
                                                        NSWindowStyleMaskResizable | NSWindowStyleMaskFullSizeContentView
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    w.releasedWhenClosed = NO;
    w.titlebarAppearsTransparent = YES;
    w.titleVisibility = NSWindowTitleHidden;
    w.contentMinSize = NSMakeSize(720, 480);
    w.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
    w.tabbingMode = NSWindowTabbingModeDisallowed;
    w.acceptsMouseMovedEvents = YES;
    lymac_view *v = view_new(cb, w, false);
    [w center];
    w.frameAutosaveName = @"Lyren";
    [w makeFirstResponder:v->view];
    [v->view report_geometry];
    return v;
}

void lymac_view_show(lymac_view *v) {
    if (!v->panel) {
        [v->window makeKeyAndOrderFront:nil];
    } else if (v->keyboard) {
        [NSApp activate];
        [v->window makeKeyAndOrderFront:nil];
        [v->window makeFirstResponder:v->view];
    } else {
        [v->window orderFrontRegardless];
    }
    [v->view report_geometry];
}

void lymac_window_set_title(lymac_view *v, const char *title) {
    v->window.title = @(title);
}

void lymac_window_set_size(lymac_view *v, int width, int height) {
    [v->window setContentSize:NSMakeSize(width, height)];
}

void lymac_window_normal_size(lymac_view *v, int *width, int *height) {
    NSRect r = v->window.contentLayoutRect;
    if (v->window.isZoomed || (v->window.styleMask & NSWindowStyleMaskFullScreen)) {
        r = [v->window contentRectForFrameRect:NSRectFromString([NSUserDefaults.standardUserDefaults stringForKey:@"NSWindow Frame Lyren"])];
    }
    *width = (int)v->view.bounds.size.width;
    *height = (int)v->view.bounds.size.height;
    if (r.size.width > 0 && r.size.height > 0) {
        *width = (int)r.size.width;
        *height = (int)r.size.height;
    }
}

void lymac_window_move(lymac_view *v) {
    if (v->last_down && (NSEvent.pressedMouseButtons & 1)) {
        [v->window performWindowDragWithEvent:v->last_down];
    }
}

void lymac_window_minimize(lymac_view *v) {
    [v->window miniaturize:nil];
}

void lymac_window_zoom(lymac_view *v) {
    [v->window zoom:nil];
}

void lymac_window_fullscreen(lymac_view *v, int on) {
    if (((v->window.styleMask & NSWindowStyleMaskFullScreen) != 0) != (on != 0)) {
        [v->window toggleFullScreen:nil];
    }
}

void lymac_window_activate(lymac_view *v) {
    [NSApp activate];
    if (v->window.isMiniaturized) {
        [v->window deminiaturize:nil];
    }
    [v->window makeKeyAndOrderFront:nil];
}

// Panels.

static NSScreen *screen_for(uint32_t id) {
    for (NSScreen *s in NSScreen.screens) {
        if ([s.deviceDescription[@"NSScreenNumber"] unsignedIntValue] == id) {
            return s;
        }
    }
    return NSScreen.mainScreen;
}

// Clicks fall through unless the pointer is over the input rectangle (or a drag started there).
static void update_passthrough(lymac_view *v) {
    const NSPoint p = [NSEvent mouseLocation];
    const NSRect f = v->window.frame;
    const NSPoint local = NSMakePoint(p.x - f.origin.x, NSMaxY(f) - p.y);
    const bool inside = NSPointInRect(local, v->input) || (!v->window.ignoresMouseEvents && NSEvent.pressedMouseButtons != 0);
    if (v->window.ignoresMouseEvents == inside) {
        v->window.ignoresMouseEvents = !inside;
    }
}

lymac_view *lymac_panel_new(const lymac_callbacks *cb, int level, uint32_t display_id, int cover_panels, int keyboard) {
    NSScreen *screen = screen_for(display_id);
    const NSRect frame = cover_panels ? screen.frame : screen.visibleFrame;
    LyrenPanel *p = [[LyrenPanel alloc] initWithContentRect:frame
                                                  styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
    p.keyboard = keyboard != 0;
    p.releasedWhenClosed = NO;
    p.opaque = NO;
    p.backgroundColor = NSColor.clearColor;
    p.hasShadow = NO;
    p.level = level == 0 ? kCGDesktopIconWindowLevel + 1 : level == 1 ? NSStatusWindowLevel : NSPopUpMenuWindowLevel;
    p.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorStationary |
                           NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorIgnoresCycle;
    p.hidesOnDeactivate = NO;
    p.acceptsMouseMovedEvents = YES;
    p.ignoresMouseEvents = YES;
    [p setFrame:frame display:NO];
    lymac_view *v = view_new(cb, p, true);
    v->keyboard = keyboard != 0;
    v->input_timer = [NSTimer timerWithTimeInterval:1.0 / 60
                                            repeats:YES
                                              block:^(NSTimer *t) {
                                                (void)t;
                                                update_passthrough(v);
                                              }];
    [NSRunLoop.mainRunLoop addTimer:v->input_timer forMode:NSRunLoopCommonModes];
    [v->view report_geometry];
    return v;
}

void lymac_panel_set_input(lymac_view *v, int x, int y, int width, int height) {
    v->input = NSMakeRect(x, y, width, height);
    update_passthrough(v);
}

// Views.

void lymac_view_free(lymac_view *v) {
    [v->input_timer invalidate];
    [v->link invalidate];
    v->view->owner = NULL;
    v->window.delegate = nil;
    [v->window orderOut:nil];
    [v->window close];
    v->input_timer = nil;
    v->link = nil;
    v->delegate = nil;
    v->view = nil;
    v->window = nil;
    v->last_down = nil;
    free(v);
}

void *lymac_view_layer(lymac_view *v) {
    return (__bridge void *)v->view.layer;
}

void lymac_view_request_frame(lymac_view *v) {
    v->frame_wanted = true;
    v->link.paused = NO;
}

void lymac_view_set_text_input(lymac_view *v, int enabled, int x, int y, int width, int height) {
    v->caret = NSMakeRect(x, y, width, height);
    if (v->text_enabled && !enabled) {
        [v->view.inputContext discardMarkedText];
        [v->view->marked setAttributedString:[NSAttributedString new]];
    }
    v->text_enabled = enabled != 0;
    if (enabled) {
        [v->view.inputContext invalidateCharacterCoordinates];
    }
}

// Screens.

int lymac_screens(lymac_screen *out, int max) {
    int n = 0;
    for (NSScreen *s in NSScreen.screens) {
        if (n == max) {
            break;
        }
        out[n].id = [s.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
        strlcpy(out[n].name, s.localizedName.UTF8String, sizeof out[n].name);
        ++n;
    }
    return n;
}

void lymac_watch_screens(void (*cb)(void *ctx), void *ctx) {
    [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationDidChangeScreenParametersNotification
                                                    object:nil
                                                     queue:NSOperationQueue.mainQueue
                                                usingBlock:^(NSNotification *n) {
                                                  (void)n;
                                                  cb(ctx);
                                                }];
}

// Pasteboard.

void lymac_clipboard_set(const char *data, unsigned long size, int png) {
    NSPasteboard *pb = NSPasteboard.generalPasteboard;
    [pb clearContents];
    if (png) {
        [pb setData:[NSData dataWithBytes:data length:size] forType:NSPasteboardTypePNG];
    } else {
        [pb setString:[[NSString alloc] initWithBytes:data length:size encoding:NSUTF8StringEncoding] ?: @"" forType:NSPasteboardTypeString];
    }
}

char *lymac_clipboard_get_text(void) {
    NSString *s = [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString];
    return s ? strdup(s.UTF8String) : NULL;
}

// The application.

@interface LyrenAppDelegate : NSObject <NSApplicationDelegate>
@end

static void (*app_quit)(void *);
static void (*app_reopen)(void *);
static void *app_ctx;

@implementation LyrenAppDelegate
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)app {
    (void)app;
    // Returning Later or Cancel would hold up logout and shutdown, and the C++ stack that owns
    // the app cannot unwind from inside this handler: save synchronously, then end at once,
    // skipping static destructors that would race the audio and network threads.
    app_quit(app_ctx);
    _exit(0);
}
- (BOOL)applicationShouldHandleReopen:(NSApplication *)app hasVisibleWindows:(BOOL)visible {
    (void)app, (void)visible;
    app_reopen(app_ctx);
    return NO;
}
- (void)applicationDidFinishLaunching:(NSNotification *)n {
    (void)n;
    [NSApp activate];
}
@end

static LyrenAppDelegate *app_delegate;

static void app_run(void) {
    [NSApp run];
}

static void app_stop(void) {
    [NSApp stop:nil];
    // stop takes effect after the next event.
    [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                        location:NSZeroPoint
                                   modifierFlags:0
                                       timestamp:0
                                    windowNumber:0
                                         context:nil
                                         subtype:0
                                           data1:0
                                           data2:0]
             atStart:YES];
}

static NSMenuItem *item(NSString *title, SEL action, NSString *key, NSEventModifierFlags mods) {
    NSMenuItem *i = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:key];
    i.keyEquivalentModifierMask = mods;
    return i;
}

void lymac_app_init(void (*quit)(void *ctx), void (*reopen)(void *ctx), void *ctx) {
    app_quit = quit;
    app_reopen = reopen;
    app_ctx = ctx;
    [NSApplication sharedApplication];
    NSApp.activationPolicy = NSApplicationActivationPolicyRegular;
    app_delegate = [LyrenAppDelegate new];
    NSApp.delegate = app_delegate;

    NSMenu *bar = [NSMenu new];
    NSMenu *app = [[NSMenu alloc] initWithTitle:@"Lyren"];
    [app addItem:item(@"About Lyren", @selector(orderFrontStandardAboutPanel:), @"", 0)];
    [app addItem:NSMenuItem.separatorItem];
    [app addItem:item(@"Hide Lyren", @selector(hide:), @"h", NSEventModifierFlagCommand)];
    [app addItem:item(@"Hide Others", @selector(hideOtherApplications:), @"h", NSEventModifierFlagCommand | NSEventModifierFlagOption)];
    [app addItem:item(@"Show All", @selector(unhideAllApplications:), @"", 0)];
    [app addItem:NSMenuItem.separatorItem];
    [app addItem:item(@"Quit Lyren", @selector(terminate:), @"q", NSEventModifierFlagCommand)];
    NSMenuItem *app_item = [NSMenuItem new];
    app_item.submenu = app;
    [bar addItem:app_item];
    NSMenu *window = [[NSMenu alloc] initWithTitle:@"Window"];
    [window addItem:item(@"Minimize", @selector(performMiniaturize:), @"m", NSEventModifierFlagCommand)];
    [window addItem:item(@"Zoom", @selector(performZoom:), @"", 0)];
    [window addItem:item(@"Close", @selector(performClose:), @"w", NSEventModifierFlagCommand)];
    [window addItem:NSMenuItem.separatorItem];
    [window addItem:item(@"Enter Full Screen", @selector(toggleFullScreen:), @"f", NSEventModifierFlagCommand | NSEventModifierFlagControl)];
    NSMenuItem *window_item = [NSMenuItem new];
    window_item.submenu = window;
    [bar addItem:window_item];
    NSApp.mainMenu = bar;
    NSApp.windowsMenu = window;

    lymac_app_run = app_run;
    lymac_app_stop = app_stop;
    [NSApp finishLaunching];
}

void lymac_app_activate(void) {
    [NSApp activate];
}

void lymac_open_external(const char *target) {
    NSString *s = @(target);
    NSURL *url = [s containsString:@"://"] ? [NSURL URLWithString:s] : [NSURL fileURLWithPath:s];
    if (!url) {
        return;
    }
    NSWorkspace *ws = NSWorkspace.sharedWorkspace;
    if (url.isFileURL && ![ws URLForApplicationToOpenURL:url]) {
        // Plain text files such as config.toml often have no default app.
        NSURL *editor = [ws URLForApplicationWithBundleIdentifier:@"com.apple.TextEdit"];
        [ws openURLs:@[ url ] withApplicationAtURL:editor configuration:[NSWorkspaceOpenConfiguration configuration] completionHandler:nil];
        return;
    }
    [ws openURL:url];
}
