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

static const struct {
    uint16_t code;
    uint32_t keysym;
} special_keys[] = {
    {kVK_Return, 0xff0d}, {kVK_ANSI_KeypadEnter, 0xff8d}, {kVK_Tab, 0xff09}, {kVK_Space, 0x20}, {kVK_Escape, 0xff1b},
    {kVK_Delete, 0xff08}, {kVK_ForwardDelete, 0xffff}, {kVK_Home, 0xff50}, {kVK_End, 0xff57}, {kVK_PageUp, 0xff55}, {kVK_PageDown, 0xff56},
    {kVK_LeftArrow, 0xff51}, {kVK_UpArrow, 0xff52}, {kVK_RightArrow, 0xff53}, {kVK_DownArrow, 0xff54},
    {kVK_F1, 0xffbe}, {kVK_F2, 0xffbf}, {kVK_F3, 0xffc0}, {kVK_F4, 0xffc1}, {kVK_F5, 0xffc2}, {kVK_F6, 0xffc3},
    {kVK_F7, 0xffc4}, {kVK_F8, 0xffc5}, {kVK_F9, 0xffc6}, {kVK_F10, 0xffc7}, {kVK_F11, 0xffc8}, {kVK_F12, 0xffc9},
};

// The character a key has on the current Latin layout, 0 for none. Input methods and other scripts type their own
// (【 for [ in Pinyin), but shortcuts go by what is printed on the key.
static UniChar latin_char(uint16_t code, bool shift) {
    TISInputSourceRef source = TISCopyCurrentASCIICapableKeyboardLayoutInputSource();
    CFDataRef layout = TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData);
    UInt32 dead = 0;
    UniChar typed[4];
    UniCharCount length = 0;
    if (layout) {
        UCKeyTranslate((const UCKeyboardLayout *)CFDataGetBytePtr(layout), code, kUCKeyActionDown, shift ? shiftKey >> 8 : 0, LMGetKbdType(),
                       kUCKeyTranslateNoDeadKeysMask, &dead, 4, &length, typed);
    }
    CFRelease(source);
    return length == 1 && typed[0] > 0x20 && typed[0] != 0x7f ? typed[0] : 0;
}

// xkb keysyms: special keys by virtual key code, the rest by their Latin character.
static uint32_t keysym_of(NSEvent *e) {
    const bool shift = (e.modifierFlags & NSEventModifierFlagShift) != 0;
    if (e.keyCode == kVK_Tab && shift) {
        return 0xfe20;
    }
    for (size_t i = 0; i < sizeof special_keys / sizeof *special_keys; ++i) {
        if (special_keys[i].code == e.keyCode) {
            return special_keys[i].keysym;
        }
    }
    const uint32_t c = latin_char(e.keyCode, shift);
    return c < 0x100 ? c : 0x01000000 | c;
}

static void send_urls(NSArray<NSURL *> *urls, void (*cb)(void *, const char *const *, int), void *ctx) {
    const char **list = malloc(urls.count * sizeof *list);
    int n = 0;
    for (NSURL *u in urls) {
        list[n++] = u.absoluteString.UTF8String;
    }
    cb(ctx, list, n);
    free(list);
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

static NSArray<NSButton *> *traffic_lights(NSWindow *w) {
    return @[ [w standardWindowButton:NSWindowCloseButton], [w standardWindowButton:NSWindowMiniaturizeButton], [w standardWindowButton:NSWindowZoomButton] ];
}

static void place(NSView *v, NSRect frame) {
    if (!NSEqualRects(v.frame, frame)) {
        v.frame = frame;
    }
}

// The traffic lights, centred in the app's 48 pt title bar.
static void layout_traffic_lights(NSWindow *w) {
    static bool busy = false; // placing them reports back here
    NSArray<NSButton *> *lights = traffic_lights(w);
    NSView *container = lights.firstObject.superview.superview;
    if (busy || !container || (w.styleMask & NSWindowStyleMaskFullScreen)) {
        return;
    }
    busy = true;
    const CGFloat bar = 48;
    place(container, NSMakeRect(container.frame.origin.x, w.frame.size.height - bar, container.frame.size.width, bar));
    CGFloat x = 20;
    for (NSButton *b in lights) {
        const NSSize size = b.frame.size;
        place(b, NSMakeRect(x, (bar - size.height) / 2, size.width, size.height));
        x += 20;
    }
    busy = false;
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
    bool passing; // the pointer is just outside that rectangle, seen but not taken
    NSArray *__strong mouse_monitors;
    // Windows: the size to come back to, held while zoomed or fullscreen.
    NSSize normal;
    bool held;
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
    if (!owner->held) {
        owner->normal = s;
    }
    owner->cb.geometry(owner->cb.ctx, (int)s.width, (int)s.height, self.window.backingScaleFactor, full, !full && !owner->panel && self.window.isZoomed);
    if (!owner->panel) {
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
    const bool button = type == lymac_ptr_press || type == lymac_ptr_release;
    // Tracking also tells a panel of a pointer that goes through it, coming and going at random while it rests there.
    // pointer_moved speaks for that one.
    if (!owner || (!button && self.window.ignoresMouseEvents)) {
        return;
    }
    const NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    owner->cb.mods(owner->cb.ctx, mods_of(e.modifierFlags));
    lymac_pointer ev = {.type = type, .x = (float)p.x, .y = (float)p.y, .time = now_ms(e)};
    if (button) {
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
    // Option composes the character it is typed with; it is not a shortcut then.
    const uint32_t mods = mods_of(e.modifierFlags);
    [self emitKey:e keysym:keysym_of(e) mods:text.length ? mods & ~(uint32_t)mod_alt : mods text:text pressed:pressed];
}

- (void)emitKey:(NSEvent *)e keysym:(uint32_t)keysym mods:(uint32_t)mods text:(NSString *)text pressed:(int)pressed {
    if (!owner) {
        return;
    }
    owner->cb.mods(owner->cb.ctx, mods);
    owner->cb.key(owner->cb.ctx, keysym, text.length ? text.UTF8String : "", pressed, pressed && e.isARepeat);
    owner->cb.mods(owner->cb.ctx, mods_of(e.modifierFlags));
}

- (void)keyDown:(NSEvent *)e {
    if (!owner) {
        return;
    }
    // In a text field, keys go through the input method and the system's key bindings. ⌘ is for shortcuts, except
    // with the keys that move or delete.
    const bool command = (e.modifierFlags & NSEventModifierFlagCommand) != 0;
    const bool editing = e.keyCode == kVK_LeftArrow || e.keyCode == kVK_RightArrow || e.keyCode == kVK_UpArrow || e.keyCode == kVK_DownArrow ||
                         e.keyCode == kVK_Delete || e.keyCode == kVK_ForwardDelete;
    if (owner->text_enabled && (!command || editing)) {
        handling = e;
        handled_text = false;
        was_composing = marked.length > 0;
        [self interpretKeyEvents:@[ e ]];
        handling = nil;
        return;
    }
    NSString *chars = command || (e.modifierFlags & NSEventModifierFlagControl) ? @"" : e.characters;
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

// The system's editing commands (⌥← by word, ⌘← to the line's start, ⌃K, a user's DefaultKeyBinding.dict ...) as the
// keys the shared text fields know. Anything else stays the key that was pressed.
- (void)doCommandBySelector:(SEL)selector {
    static const struct {
        const char *name;
        uint32_t keysym, mods;
    } commands[] = {
        {"moveLeft:", 0xff51, 0},
        {"moveRight:", 0xff53, 0},
        {"moveUp:", 0xff52, 0},
        {"moveDown:", 0xff54, 0},
        {"moveBackward:", 0xff51, 0},
        {"moveForward:", 0xff53, 0},
        {"moveWordLeft:", 0xff51, mod_ctrl},
        {"moveWordRight:", 0xff53, mod_ctrl},
        {"moveToLeftEndOfLine:", 0xff50, 0},
        {"moveToRightEndOfLine:", 0xff57, 0},
        {"moveToBeginningOfLine:", 0xff50, 0},
        {"moveToEndOfLine:", 0xff57, 0},
        {"moveToBeginningOfParagraph:", 0xff50, 0},
        {"moveToEndOfParagraph:", 0xff57, 0},
        {"moveToBeginningOfDocument:", 0xff50, mod_ctrl},
        {"moveToEndOfDocument:", 0xff57, mod_ctrl},
        {"moveLeftAndModifySelection:", 0xff51, mod_shift},
        {"moveRightAndModifySelection:", 0xff53, mod_shift},
        {"moveWordLeftAndModifySelection:", 0xff51, mod_ctrl | mod_shift},
        {"moveWordRightAndModifySelection:", 0xff53, mod_ctrl | mod_shift},
        {"moveToLeftEndOfLineAndModifySelection:", 0xff50, mod_shift},
        {"moveToRightEndOfLineAndModifySelection:", 0xff57, mod_shift},
        {"moveToBeginningOfDocumentAndModifySelection:", 0xff50, mod_ctrl | mod_shift},
        {"moveToEndOfDocumentAndModifySelection:", 0xff57, mod_ctrl | mod_shift},
        {"deleteBackward:", 0xff08, 0},
        {"deleteForward:", 0xffff, 0},
        {"deleteWordBackward:", 0xff08, mod_ctrl},
        {"deleteWordForward:", 0xffff, mod_ctrl},
        {"deleteToBeginningOfLine:", 0xff08, mod_ctrl | mod_shift},
        {"deleteToEndOfLine:", 0xffff, mod_ctrl | mod_shift},
        {"deleteToEndOfParagraph:", 0xffff, mod_ctrl | mod_shift},
    };
    if (!owner || !handling) {
        return;
    }
    handled_text = true;
    const char *name = sel_getName(selector);
    for (size_t i = 0; i < sizeof commands / sizeof *commands; ++i) {
        if (strcmp(name, commands[i].name) == 0) {
            [self emitKey:handling keysym:commands[i].keysym mods:commands[i].mods text:@"" pressed:1];
            return;
        }
    }
    [self emitKey:handling text:@"" pressed:1];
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
    send_urls(urls, owner->cb.drop, owner->cb.ctx);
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

// Frames wait while nothing of the window shows (covered, minimised, on another space), as Wayland compositors hold
// them back, so an animation does not keep drawing for nobody.
static void update_link(lymac_view *v) {
    v->link.paused = !v->frame_wanted || !(v->window.occlusionState & NSWindowOcclusionStateVisible);
}

@interface LyrenWindowDelegate : NSObject <NSWindowDelegate>
@end

@implementation LyrenWindowDelegate {
  @public
    lymac_view *owner;
    bool relayout_queued;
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
// AppKit lays the title bar out again on a resize, a new title, a change of appearance and more; follow each time.
// A button ignores being placed while AppKit moves it, so the last one is placed once AppKit is done.
- (void)titlebarChanged:(NSNotification *)n {
    (void)n;
    NSWindow *w = owner->window;
    layout_traffic_lights(w);
    if (!relayout_queued) {
        relayout_queued = true;
        dispatch_async(dispatch_get_main_queue(), ^{
          self->relayout_queued = false;
          layout_traffic_lights(w);
        });
    }
}
- (void)windowDidChangeOcclusionState:(NSNotification *)n {
    (void)n;
    update_link(owner);
}
- (void)windowDidEnterFullScreen:(NSNotification *)n {
    (void)n;
    [owner->view report_geometry];
}
- (void)windowWillEnterFullScreen:(NSNotification *)n {
    (void)n;
    owner->held = true;
}
- (BOOL)windowShouldZoom:(NSWindow *)w toFrame:(NSRect)frame {
    (void)frame;
    owner->held = !w.isZoomed;
    return YES;
}
- (void)windowDidEndLiveResize:(NSNotification *)n {
    (void)n;
    owner->held = false;
    [owner->view report_geometry];
}
- (void)windowDidExitFullScreen:(NSNotification *)n {
    (void)n;
    owner->held = owner->window.isZoomed;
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

static bool interactive = false;

void lymac_app_interactive(void) {
    interactive = true;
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
    for (NSButton *b in traffic_lights(w)) {
        [NSNotificationCenter.defaultCenter addObserver:v->delegate selector:@selector(titlebarChanged:) name:NSViewFrameDidChangeNotification object:b];
    }
    NSView *container = traffic_lights(w).firstObject.superview.superview;
    container.postsFrameChangedNotifications = YES;
    [NSNotificationCenter.defaultCenter addObserver:v->delegate selector:@selector(titlebarChanged:) name:NSViewFrameDidChangeNotification object:container];
    [w center];
    if (interactive) {
        w.frameAutosaveName = @"Lyren";
    }
    [w makeFirstResponder:v->view];
    [v->view report_geometry];
    return v;
}

void lymac_view_show(lymac_view *v) {
    LyrenView *view = v->view;
    dispatch_async(dispatch_get_main_queue(), ^{
      lymac_view *o = view->owner;
      if (!o) {
          return; // closed before it ever showed
      }
      if (!interactive) {
          [o->window orderFrontRegardless];
      } else if (!o->panel) {
          [o->window makeKeyAndOrderFront:nil];
      } else if (o->keyboard) {
          [NSApp activate];
          [o->window makeKeyAndOrderFront:nil];
          [o->window makeFirstResponder:o->view];
      } else {
          [o->window orderFrontRegardless];
      }
      [o->view report_geometry];
    });
}

void lymac_window_set_title(lymac_view *v, const char *title) {
    v->window.title = @(title);
}

void lymac_window_set_size(lymac_view *v, int width, int height) {
    [v->window setContentSize:NSMakeSize(width, height)];
}

void lymac_window_normal_size(lymac_view *v, int *width, int *height) {
    *width = (int)v->normal.width;
    *height = (int)v->normal.height;
}

void lymac_window_move(lymac_view *v) {
    if (v->last_down && (NSEvent.pressedMouseButtons & 1)) {
        [v->window performWindowDragWithEvent:v->last_down];
    }
}

void lymac_window_minimize(lymac_view *v) {
    [v->window miniaturize:nil];
}

void lymac_window_titlebar_action(lymac_view *v) {
    NSString *action = [NSUserDefaults.standardUserDefaults stringForKey:@"AppleActionOnDoubleClick"];
    if ([action isEqualToString:@"Minimize"]) {
        [v->window performMiniaturize:nil];
    } else if (![action isEqualToString:@"None"]) {
        [v->window performZoom:nil];
    }
}

void lymac_window_set_buttons_opacity(lymac_view *v, float opacity) {
    for (NSButton *b in traffic_lights(v->window)) {
        b.alphaValue = opacity;
    }
}

void lymac_window_set_backdrop(lymac_view *v, int dark, float r, float g, float b) {
    v->window.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    v->window.backgroundColor = [NSColor colorWithSRGBRed:r green:g blue:b alpha:1];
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

static NSPoint pointer_in(lymac_view *v) {
    const NSPoint p = [NSEvent mouseLocation];
    const NSRect f = v->window.frame;
    return NSMakePoint(p.x - NSMinX(f), NSMaxY(f) - p.y);
}

static void report_pointer(lymac_view *v, int type) {
    const NSPoint p = pointer_in(v);
    const lymac_pointer e = {.type = type, .x = (float)p.x, .y = (float)p.y, .time = (uint32_t)(NSProcessInfo.processInfo.systemUptime * 1000)};
    v->cb.pointer(v->cb.ctx, &e);
}

static void pointer_moved(lymac_view *v) {
    const NSPoint p = pointer_in(v);
    const bool was_through = v->window.ignoresMouseEvents, was_passing = v->passing;
    // Clicks fall through unless the pointer is over the input rectangle (or a drag started there).
    const bool through = !NSPointInRect(p, v->input) && (was_through || NSEvent.pressedMouseButtons == 0);
    if (through != was_through) {
        v->window.ignoresMouseEvents = through;
    }
    v->passing = through && NSPointInRect(p, NSInsetRect(v->input, -48, -48));
    // The system reports the pointer to the panel from the next move on, but a pointer may stop where it came in.
    if (through != was_through || (was_passing && !v->passing)) {
        report_pointer(v, through ? lymac_ptr_leave : lymac_ptr_enter);
    }
    // A motion without an enter leaves the cursor to the app below.
    if (v->passing) {
        report_pointer(v, lymac_ptr_motion);
    }
}

// Private calls, and weak so that a system without them still starts Lyren.
extern int CGSMainConnectionID(void) __attribute__((weak_import));
extern uint64_t CGSSpaceCreate(int connection, int flag, CFDictionaryRef options) __attribute__((weak_import));
extern void CGSShowSpaces(int connection, CFArrayRef spaces) __attribute__((weak_import));
extern void CGSAddWindowsToSpaces(int connection, CFArrayRef windows, CFArrayRef spaces) __attribute__((weak_import));

// Swiping from one desktop to the next takes every window along, even those that join all of them. One in a space of its
// own stays where it is; that space has the level of the others, so open menus still go over it.
static void stay_put(NSWindow *w) {
    if (!CGSMainConnectionID || !CGSSpaceCreate || !CGSShowSpaces || !CGSAddWindowsToSpaces) {
        return;
    }
    const int connection = CGSMainConnectionID();
    static NSArray *space;
    if (!space) {
        space = @[ @(CGSSpaceCreate(connection, 1, NULL)) ];
        CGSShowSpaces(connection, (__bridge CFArrayRef)space);
    }
    CGSAddWindowsToSpaces(connection, (__bridge CFArrayRef) @[ @(w.windowNumber) ], (__bridge CFArrayRef)space);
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
    // Status items share their level with NSStatusWindowLevel; a panel that covers the menu bar goes over them.
    const NSInteger above = cover_panels ? NSStatusWindowLevel + 1 : NSStatusWindowLevel;
    p.level = level == 0 ? kCGDesktopIconWindowLevel + 1 : level == 1 ? above : NSPopUpMenuWindowLevel;
    p.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorStationary |
                           NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorIgnoresCycle;
    p.hidesOnDeactivate = NO;
    p.acceptsMouseMovedEvents = YES;
    p.ignoresMouseEvents = YES;
    [p setFrame:frame display:NO];
    if (level == 1) {
        stay_put(p);
    }
    lymac_view *v = view_new(cb, p, true);
    v->keyboard = keyboard != 0;
    // The pointer's moves go to other apps while the panel lets them through, and to this one while it does not.
    const NSEventMask moves = NSEventMaskMouseMoved | NSEventMaskLeftMouseDragged | NSEventMaskLeftMouseUp;
    v->mouse_monitors = @[
        [NSEvent addGlobalMonitorForEventsMatchingMask:moves
                                               handler:^(NSEvent *e) {
                                                 (void)e;
                                                 pointer_moved(v);
                                               }],
        [NSEvent addLocalMonitorForEventsMatchingMask:moves
                                              handler:^NSEvent *(NSEvent *e) {
                                                pointer_moved(v);
                                                return e;
                                              }],
    ];
    [v->view report_geometry];
    return v;
}

void lymac_panel_set_input(lymac_view *v, int x, int y, int width, int height) {
    v->input = NSMakeRect(x, y, width, height);
    pointer_moved(v);
}

// Views.

void lymac_view_free(lymac_view *v) {
    for (id monitor in v->mouse_monitors) {
        [NSEvent removeMonitor:monitor];
    }
    [v->link invalidate];
    v->view->owner = NULL;
    v->window.delegate = nil;
    [NSNotificationCenter.defaultCenter removeObserver:v->delegate];
    [v->window orderOut:nil];
    [v->window close];
    v->mouse_monitors = nil;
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
    update_link(v);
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

void lymac_screen_notch(uint32_t display_id, float *width, float *height) {
    NSScreen *s = screen_for(display_id);
    // The menu bar runs on either side of a notch.
    const NSRect left = s.auxiliaryTopLeftArea, right = s.auxiliaryTopRightArea;
    const bool notched = left.size.width > 0 && right.size.width > 0;
    *width = notched ? (float)(NSMinX(right) - NSMaxX(left)) : 0;
    *height = notched ? (float)s.safeAreaInsets.top : 0;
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

static lymac_app_callbacks app_cb;

@implementation LyrenAppDelegate
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)app {
    (void)app;
    // Returning Later or Cancel would hold up logout and shutdown, and the C++ stack that owns
    // the app cannot unwind from inside this handler: save synchronously, then end at once,
    // skipping static destructors that would race the audio and network threads.
    app_cb.quit(app_cb.ctx);
    _exit(0);
}
- (BOOL)applicationShouldHandleReopen:(NSApplication *)app hasVisibleWindows:(BOOL)visible {
    (void)app, (void)visible;
    app_cb.reopen(app_cb.ctx);
    return NO;
}
- (void)application:(NSApplication *)app openURLs:(NSArray<NSURL *> *)urls {
    (void)app;
    send_urls(urls, app_cb.open, app_cb.ctx);
}
- (void)applicationDidFinishLaunching:(NSNotification *)n {
    (void)n;
    if (interactive) {
        [NSApp activate];
    }
}
- (void)openSettings:(id)sender {
    (void)sender;
    app_cb.settings(app_cb.ctx);
}
@end

static LyrenAppDelegate *app_delegate;

// The app and its first window are built before the run loop, which has pools of its own. Without this one, what they
// autorelease would live until the process ends, that window included.
extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);
static void *launch_pool;

static void app_run(void) {
    if (launch_pool) {
        objc_autoreleasePoolPop(launch_pool);
        launch_pool = NULL;
    }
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

void lymac_app_menu(const char *const *titles) {
    const NSEventModifierFlags cmd = NSEventModifierFlagCommand;
    NSMenu *bar = [NSMenu new];
    NSMenu *app = [[NSMenu alloc] initWithTitle:@"Lyren"];
    [app addItem:item(@(titles[lymac_menu_about]), @selector(orderFrontStandardAboutPanel:), @"", 0)];
    [app addItem:NSMenuItem.separatorItem];
    [app addItem:item(@(titles[lymac_menu_settings]), @selector(openSettings:), @",", cmd)];
    [app addItem:NSMenuItem.separatorItem];
    [app addItem:item(@(titles[lymac_menu_hide]), @selector(hide:), @"h", cmd)];
    [app addItem:item(@(titles[lymac_menu_hide_others]), @selector(hideOtherApplications:), @"h", cmd | NSEventModifierFlagOption)];
    [app addItem:item(@(titles[lymac_menu_show_all]), @selector(unhideAllApplications:), @"", 0)];
    [app addItem:NSMenuItem.separatorItem];
    [app addItem:item(@(titles[lymac_menu_quit]), @selector(terminate:), @"q", cmd)];
    NSMenu *window = [[NSMenu alloc] initWithTitle:@(titles[lymac_menu_window])];
    [window addItem:item(@(titles[lymac_menu_minimize]), @selector(performMiniaturize:), @"m", cmd)];
    [window addItem:item(@(titles[lymac_menu_zoom]), @selector(performZoom:), @"", 0)];
    [window addItem:item(@(titles[lymac_menu_close]), @selector(performClose:), @"w", cmd)];
    [window addItem:NSMenuItem.separatorItem];
    [window addItem:item(@(titles[lymac_menu_fullscreen]), @selector(toggleFullScreen:), @"f", cmd | NSEventModifierFlagControl)];
    for (NSMenu *menu in @[ app, window ]) {
        NSMenuItem *holder = [NSMenuItem new];
        holder.submenu = menu;
        [bar addItem:holder];
    }
    NSApp.mainMenu = bar;
    NSApp.windowsMenu = window;
}

void lymac_app_init(const lymac_app_callbacks *cb) {
    if (!launch_pool) {
        launch_pool = objc_autoreleasePoolPush();
    }
    app_cb = *cb;
    [NSApplication sharedApplication];
    // Tests and scripted runs must never become the active app, which would take the keyboard from the user.
    NSApp.activationPolicy = interactive ? NSApplicationActivationPolicyRegular : NSApplicationActivationPolicyProhibited;
    app_delegate = [LyrenAppDelegate new];
    NSApp.delegate = app_delegate;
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

// The audio types Info.plist lists first.
static NSArray<NSString *> *audio_types(void) {
    NSArray<NSDictionary *> *documents = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleDocumentTypes"];
    return documents.firstObject[@"LSItemContentTypes"];
}

static bool opens_type(NSString *type) {
    NSURL *app = [NSWorkspace.sharedWorkspace URLForApplicationToOpenContentType:[UTType typeWithIdentifier:type]];
    return app && [[NSBundle bundleWithURL:app].bundleIdentifier isEqualToString:NSBundle.mainBundle.bundleIdentifier];
}

int lymac_is_default_player(void) {
    for (NSString *type in audio_types()) {
        if (!opens_type(type)) {
            return 0;
        }
    }
    return 1;
}

static void make_default(NSUInteger from, void (*done)(void *, int), void *ctx) {
    NSArray<NSString *> *types = audio_types();
    while (from < types.count && opens_type(types[from])) {
        ++from;
    }
    if (from == types.count) {
        done(ctx, 1);
        return;
    }
    [NSWorkspace.sharedWorkspace setDefaultApplicationAtURL:NSBundle.mainBundle.bundleURL
                                          toOpenContentType:[UTType typeWithIdentifier:types[from]]
                                          completionHandler:^(NSError *error) {
                                            dispatch_async(dispatch_get_main_queue(), ^{
                                              if (error) {
                                                  done(ctx, 0);
                                              } else {
                                                  make_default(from + 1, done, ctx);
                                              }
                                            });
                                          }];
}

void lymac_make_default_player(void (*done)(void *ctx, int ok), void *ctx) {
    make_default(0, done, ctx);
}

// Hot keys.

static void (*hot_pressed)(void *, int);
static void *hot_ctx;

static OSStatus on_hot_key(EventHandlerCallRef next, EventRef e, void *data) {
    (void)next, (void)data;
    EventHotKeyID id;
    GetEventParameter(e, kEventParamDirectObject, typeEventHotKeyID, NULL, sizeof id, NULL, &id);
    hot_pressed(hot_ctx, (int)id.id);
    return noErr;
}

// The key for a keysym, adding Shift where its character needs it; -1 for none.
static int key_code_of(uint32_t keysym, uint32_t *mods) {
    for (size_t i = 0; i < sizeof special_keys / sizeof *special_keys; ++i) {
        if (special_keys[i].keysym == keysym) {
            return special_keys[i].code;
        }
    }
    for (uint32_t shift = 0; shift <= mod_shift; ++shift) {
        // The keypad, which starts past the grave key, repeats characters of the main block.
        for (uint16_t code = 0; code <= kVK_ANSI_Grave; ++code) {
            if (latin_char(code, shift != 0) == keysym) {
                *mods |= shift;
                return code;
            }
        }
    }
    return -1;
}

void lymac_hot_keys(const lymac_hot_key *keys, void (*pressed)(void *ctx, int which), void *ctx) {
    static EventHandlerRef handler;
    static EventHotKeyRef taken[lymac_hot_count];
    hot_pressed = pressed;
    hot_ctx = ctx;
    if (!handler) {
        const EventTypeSpec type = {kEventClassKeyboard, kEventHotKeyPressed};
        InstallApplicationEventHandler(on_hot_key, 1, &type, NULL, &handler);
    }
    for (int i = 0; i < lymac_hot_count; ++i) {
        if (taken[i]) {
            UnregisterEventHotKey(taken[i]);
            taken[i] = NULL;
        }
        uint32_t mods = keys[i].mods;
        const int code = keys[i].keysym ? key_code_of(keys[i].keysym, &mods) : -1;
        if (code >= 0) {
            const UInt32 carbon = ((mods & mod_shift) ? shiftKey : 0) | ((mods & mod_ctrl) ? cmdKey : 0) | ((mods & mod_alt) ? optionKey : 0) |
                                  ((mods & mod_super) ? controlKey : 0);
            RegisterEventHotKey((UInt32)code, carbon, (EventHotKeyID){'lyrn', (UInt32)i}, GetApplicationEventTarget(), 0, &taken[i]);
        }
    }
}
