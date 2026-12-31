#include "native.hpp"
#import <AppKit/AppKit.h>
#import <AVFoundation/AVFoundation.h>
#import <CoreLocation/CoreLocation.h>
#import <PDFKit/PDFKit.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <Carbon/Carbon.h>
#import <CoreGraphics/CoreGraphics.h>
#import <QuartzCore/CAMetalLayer.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <UserNotifications/UserNotifications.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <math.h>
#include <new>
#include <pthread.h>

asm(".linker_option \"-framework\", \"AVFoundation\"");
asm(".linker_option \"-framework\", \"CoreLocation\"");
asm(".linker_option \"-framework\", \"PDFKit\"");
asm(".linker_option \"-framework\", \"ScreenCaptureKit\"");
asm(".linker_option \"-framework\", \"AppKit\"");
asm(".linker_option \"-framework\", \"Carbon\"");
asm(".linker_option \"-framework\", \"UserNotifications\"");
asm(".linker_option \"-framework\", \"UniformTypeIdentifiers\"");
asm(".linker_option \"-framework\", \"QuartzCore\"");
asm(".linker_option \"-framework\", \"CoreGraphics\"");

@interface VuiMacosView : NSView <NSTextInputClient, NSDraggingDestination> {
  @public
    ffi::MacosWindow *data_;
    NSTrackingArea *tracking_;
    NSString *marked_;
    NSRange marked_selection_;
    NSUInteger marked_origin_;
}
@end

@interface VuiMacosFramelessWindow : NSWindow
@end

@interface VuiMacosDelegate : NSObject <NSWindowDelegate> {
  @public
    ffi::MacosWindow *data_;
}
- (void)displayChanged:(NSNotification *)notification;
- (void)appearanceChanged:(NSNotification *)notification;
- (void)fileFilterChanged:(NSPopUpButton *)sender;
- (void)trayClicked:(NSStatusBarButton *)sender;
- (void)menuClicked:(NSMenuItem *)sender;
@end

@interface VuiDesktopRequest : NSObject <CLLocationManagerDelegate> {
  @public
    VuiMacosDelegate *owner_;
    uint64_t id_;
    id activity_;
    CLLocationManager *location_;
    unsigned seconds_;
    NSTimeInterval last_;
    BOOL started_, printing_;
    NSWindow *sheet_;
}
@property(atomic) BOOL stopped;
- (ffi::MacosWindow *)current;
- (void)stop;
- (void)finish:(ffi::MacosStatus)status;
@end

@interface VuiMacosApplicationDelegate : NSObject <NSApplicationDelegate, UNUserNotificationCenterDelegate>
@end

@interface VuiNotificationTarget : NSObject {
  @public
    void *context_;
    void (*callback_)(void *, uint64_t, ffi::MacosStatus);
    NSMutableSet<NSNumber *> *pending_;
    NSString *prefix_;
}
- (NSString *)identifier:(uint64_t)value;
@end

@implementation VuiNotificationTarget
- (instancetype)init {
    if ((self = [super init])) {
        pending_ = [[NSMutableSet alloc] init];
        prefix_ = [[NSUUID UUID].UUIDString retain];
    }
    return self;
}
- (void)dealloc {
    [pending_ release];
    [prefix_ release];
    [super dealloc];
}
- (NSString *)identifier:(uint64_t)value {
    return [prefix_ stringByAppendingFormat:@".%llu", value];
}
@end

namespace ffi {
namespace {
void remove_shortcuts(MacosWindow *window);
auto native_string(MacosBytes text) -> NSString * {
    if ((!text.data && text.size) || text.size > UINT32_MAX)
        return nil;
    return [[[NSString alloc] initWithBytes:text.data ? text.data : ""
                                     length:text.size
                                   encoding:NSUTF8StringEncoding] autorelease];
}
auto native_boundary(NSString *text, NSUInteger offset) -> bool {
    if (!text || offset > text.length)
        return false;
    if (offset && offset < text.length) {
        auto before = [text characterAtIndex:offset - 1], after = [text characterAtIndex:offset];
        if (before >= 0xd800 && before <= 0xdbff && after >= 0xdc00 && after <= 0xdfff)
            return false;
    }
    return true;
}
auto byte_offset(NSString *text, NSUInteger offset, uint32_t &output) -> bool {
    if (!native_boundary(text, offset))
        return false;
    NSData *encoded = [[text substringToIndex:offset] dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
    if (!encoded || encoded.length > UINT32_MAX)
        return false;
    output = uint32_t(encoded.length);
    return true;
}
auto native_offset(NSString *text, uint32_t offset) -> NSUInteger {
    NSData *encoded = [text dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
    if (!encoded || offset > encoded.length)
        return NSNotFound;
    NSString *prefix = [[[NSString alloc] initWithBytes:encoded.bytes
                                                 length:offset
                                               encoding:NSUTF8StringEncoding] autorelease];
    return prefix ? prefix.length : NSNotFound;
}
auto bytes(NSData *data) -> MacosBytes { return { static_cast<const char *>(data.bytes), data.length }; }
auto modifiers(NSEventModifierFlags flags) -> unsigned {
    return unsigned(bool(flags & NSEventModifierFlagShift)) |
           (unsigned(bool(flags & NSEventModifierFlagControl)) << 1) |
           (unsigned(bool(flags & NSEventModifierFlagOption)) << 2) |
           (unsigned(bool(flags & NSEventModifierFlagCommand)) << 3);
}
auto phase(NSEventPhase value) -> MacosScrollPhase {
    if (value & (NSEventPhaseBegan | NSEventPhaseMayBegin))
        return MacosScrollPhase::Begin;
    if (value & (NSEventPhaseEnded | NSEventPhaseCancelled))
        return MacosScrollPhase::End;
    if (value & (NSEventPhaseChanged | NSEventPhaseStationary))
        return MacosScrollPhase::Update;
    return MacosScrollPhase::Unknown;
}
auto screen_top() -> CGFloat {
    NSScreen *screen = [[NSScreen screens] firstObject];
    return screen ? NSMaxY(screen.frame) : 0;
}
auto pixel_extent(CGFloat value) -> uint32_t {
    return isfinite(value) && value > 0 && value <= UINT32_MAX ? uint32_t(value + .5) : 0;
}
} // namespace

struct MacosWindow {
    void *context {};
    MacosCallbacks callbacks;
    NSWindow *window {};
    VuiMacosView *view {};
    VuiMacosDelegate *delegate {};
    CAMetalLayer *layer {};
    NSString *surrounding {};
    NSMutableDictionary<NSNumber *, NSObject *> *requests {};
    NSSavePanel *chooser {};
    NSStatusItem *tray {};
    NSMenu *tray_menu {}, *context_menu {};
    uint64_t menu_action {};
    bool file_drop {};
    MacosNotifications notifications;
    NSMutableArray<NSURL *> *screenshots {};
    bool watching_appearance {};
    MacosTextState text_state;
    MacosGeometry dimensions;
    MacosDecoration decoration { MacosDecoration::System };
    bool cancelling_text {}, pointer_inside {}, focused {}, window_drag_press {}, caption_clicked {};
    bool control_click {};
    NSEvent *pending_window_drag {};
    MacosWindow *retired_next {};
    void *retired_owner {};
    void (*destroy_owner)(void *) {};

    ~MacosWindow() {
        @autoreleasepool {
            if (view)
                view->data_ = nullptr;
            if (delegate)
                delegate->data_ = nullptr;
            stop_desktop();
            if (delegate)
                [[NSNotificationCenter defaultCenter] removeObserver:delegate];
            [window setDelegate:nil];
            [layer setDelegate:nil];
            [view setLayer:nil];
            [window setContentView:nil];
            [window orderOut:nil];
            [window close];
            [view release];
            [delegate release];
            [layer release];
            [window release];
            [surrounding release];
            [pending_window_drag release];
        }
    }
    auto is_active() const -> bool { return callbacks.is_active(context); }
    auto can_request(uint64_t request) -> bool {
        if (!requests)
            requests = [[NSMutableDictionary alloc] init];
        return requests && requests.count < 32 && !requests[@(request)];
    }
    void stop_desktop() {
        macos_set_file_drop(this, false);
        macos_remove_tray(this);
        remove_shortcuts(this);
        [context_menu cancelTracking];
        context_menu = nil;
        for (NSURL *url in screenshots)
            [[NSFileManager defaultManager] removeItemAtURL:url error:nil];
        macos_deliver_screenshots(this);
        notifications.close();
        if (watching_appearance) {
            watching_appearance = false;
            [[NSNotificationCenter defaultCenter] removeObserver:delegate
                                                            name:NSSystemColorsDidChangeNotification
                                                          object:nil];
            [[[NSWorkspace sharedWorkspace] notificationCenter] removeObserver:delegate];
        }
        NSSavePanel *panel = [[chooser retain] autorelease];
        chooser = nil;
        auto *pending = requests;
        requests = nil;
        for (NSObject *token in pending.allValues)
            if ([token isKindOfClass:[VuiDesktopRequest class]])
                [(VuiDesktopRequest *)token stop];
        [pending release];
        [panel cancel:nil];
    }
    void appearance_changed() {
        if (!watching_appearance || !is_active())
            return;
        __block MacosAppearance value;
        value.high_contrast = [NSWorkspace sharedWorkspace].accessibilityDisplayShouldIncreaseContrast;
        if (@available(macOS 10.14, *)) {
            NSAppearance *appearance = window.effectiveAppearance;
            NSString *match = [appearance bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]];
            value.dark = [match isEqualToString:NSAppearanceNameDarkAqua];
            auto read_accent = ^{
              NSColor *color = [[NSColor controlAccentColor] colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
              if (color) {
                  auto channel = [](CGFloat component) {
                      return uint32_t(fmin(1, fmax(0, component)) * 255 + .5);
                  };
                  value.accent = (channel(color.redComponent) << 16) | (channel(color.greenComponent) << 8) |
                                 channel(color.blueComponent);
                  value.has_accent = true;
              }
            };
            if (@available(macOS 11.0, *))
                [appearance performAsCurrentDrawingAppearance:read_accent];
            else
                read_accent();
        }
        callbacks.appearance(context, value);
    }
    void hide_system_title_bar() const {
        if (decoration != MacosDecoration::Client)
            return;
        [window setTitleVisibility:NSWindowTitleHidden];
        [window setTitlebarAppearsTransparent:YES];
        [[window standardWindowButton:NSWindowCloseButton] setHidden:YES];
        [[window standardWindowButton:NSWindowMiniaturizeButton] setHidden:YES];
        [[window standardWindowButton:NSWindowZoomButton] setHidden:YES];
    }
    void emit(MacosEvent event, NSEvent *native = nil) {
        if (!is_active() || !callbacks.event)
            return;
        if (native && isfinite(native.timestamp) && native.timestamp >= 0)
            event.timestamp = native.timestamp;
        callbacks.event(context, event);
    }
    void geometry() {
        if (!window || !view)
            return;
        auto bounds = view.bounds, backing = [view convertRectToBacking:bounds];
        auto scale = window.backingScaleFactor;
        if (!isfinite(scale) || scale <= 0)
            scale = 1;
        auto content = [window contentRectForFrameRect:window.frame];
        dimensions.width = bounds.size.width;
        dimensions.height = bounds.size.height;
        dimensions.x = content.origin.x;
        dimensions.y = screen_top() - NSMaxY(content);
        dimensions.scale = scale;
        dimensions.pixel_width = pixel_extent(backing.size.width);
        dimensions.pixel_height = pixel_extent(backing.size.height);
        dimensions.minimized = window.miniaturized;
        dimensions.suspended = dimensions.minimized || !(window.occlusionState & NSWindowOcclusionStateVisible) ||
                               !dimensions.pixel_width || !dimensions.pixel_height;
        dimensions.fullscreen = bool(window.styleMask & NSWindowStyleMaskFullScreen);
        dimensions.maximized = !dimensions.fullscreen && window.zoomed;
        [layer setContentsScale:scale];
        [layer setDrawableSize:CGSizeMake(dimensions.pixel_width, dimensions.pixel_height)];
        if (is_active() && callbacks.geometry)
            callbacks.geometry(context, dimensions);
    }
    auto in_caption(NSEvent *event) const -> bool {
        if (!is_active() || decoration == MacosDecoration::System || dimensions.fullscreen || !callbacks.can_drag)
            return false;
        const auto point = [view convertPoint:event.locationInWindow fromView:nil];
        return callbacks.can_drag(context, point.x, point.y);
    }
    void clear_window_drag() {
        [pending_window_drag release];
        pending_window_drag = nil;
    }
    auto begin_window_move(NSEvent *event) -> bool {
        if (event.type != NSEventTypeLeftMouseDown)
            return false;
        clear_window_drag();
        window_drag_press = in_caption(event);
        if (!window_drag_press) {
            caption_clicked = false;
            return false;
        }
        pending_window_drag = [event retain];
        return true;
    }
    void drag_window(NSEvent *event) {
        if (!pending_window_drag)
            return;
        const auto start = pending_window_drag.locationInWindow, current = event.locationInWindow;
        const auto dx = current.x - start.x, dy = current.y - start.y;
        if (dx * dx + dy * dy < 25)
            return;
        auto *press = pending_window_drag;
        pending_window_drag = nil;
        caption_clicked = false;
        if (in_caption(press))
            [window performWindowDragWithEvent:press];
        [press release];
    }
    auto end_window_move(NSEvent *event) -> bool {
        if (event.type != NSEventTypeLeftMouseUp || !window_drag_press)
            return false;
        window_drag_press = false;
        const bool clicked = pending_window_drag && in_caption(event);
        const bool double_click = clicked && caption_clicked && pending_window_drag.clickCount == 2;
        caption_clicked = clicked && !double_click;
        clear_window_drag();
        if (double_click)
            [window zoom:nil];
        return true;
    }
    void pointer(NSEvent *native, MacosEventKind kind) {
        auto point = [view convertPoint:native.locationInWindow fromView:nil];
        MacosEvent event;
        event.kind = kind;
        event.x = point.x;
        event.y = point.y;
        event.modifiers = modifiers(native.modifierFlags);
        event.button = int(native.buttonNumber);
        if (native.type == NSEventTypeLeftMouseDown)
            control_click = (native.modifierFlags & NSEventModifierFlagControl) != 0;
        // The modifier may be released before the mouse button.
        if (control_click && (native.type == NSEventTypeLeftMouseDown || native.type == NSEventTypeLeftMouseUp)) {
            event.button = 1;
            if (native.type == NSEventTypeLeftMouseUp)
                control_click = false;
        }
        if (!pointer_inside && kind != MacosEventKind::Leave) {
            pointer_inside = true;
            MacosEvent entered = event;
            entered.kind = MacosEventKind::Enter;
            emit(entered, native);
        }
        if (kind == MacosEventKind::Leave)
            pointer_inside = false;
        emit(event, native);
    }
    void focus(bool value) {
        if (focused == value)
            return;
        if (!value) {
            clear_window_drag();
            caption_clicked = false;
            control_click = false;
            cancel_text();
        }
        focused = value;
        MacosEvent event;
        event.kind = value ? MacosEventKind::FocusGained : MacosEventKind::FocusLost;
        emit(event);
    }
    auto selected() const -> NSRange {
        if (!text_state.enabled || !text_state.surrounding_present)
            return NSMakeRange(NSNotFound, 0);
        auto anchor = native_offset(surrounding, text_state.anchor),
             cursor = native_offset(surrounding, text_state.cursor);
        if (anchor == NSNotFound || cursor == NSNotFound)
            return NSMakeRange(NSNotFound, 0);
        return NSMakeRange(anchor < cursor ? anchor : cursor, anchor < cursor ? cursor - anchor : anchor - cursor);
    }
    auto displayed() const -> NSString * {
        NSString *source = surrounding ? surrounding : @"";
        auto range = selected();
        if (!view->marked_ || !view->marked_.length || range.location == NSNotFound ||
            NSMaxRange(range) > source.length)
            return source;
        NSMutableString *result = [[source mutableCopy] autorelease];
        [result replaceCharactersInRange:range withString:view->marked_];
        return result;
    }
    auto replacement(MacosTextTransaction &transaction, NSRange range) -> bool {
        if (range.location == NSNotFound)
            return true;
        if (range.length > NSUIntegerMax - range.location)
            return false;
        if (view->marked_ && view->marked_.length && range.location >= view->marked_origin_ &&
            NSMaxRange(range) <= view->marked_origin_ + view->marked_.length)
            return native_boundary(view->marked_, range.location - view->marked_origin_) &&
                   native_boundary(view->marked_, NSMaxRange(range) - view->marked_origin_);
        if (!text_state.surrounding_present)
            return range.length == 0;
        auto selection = selected();
        if (selection.location == NSNotFound || range.location > selection.location ||
            NSMaxRange(range) < NSMaxRange(selection))
            return false;
        uint32_t start {}, end {};
        if (!byte_offset(surrounding, range.location, start) || !byte_offset(surrounding, NSMaxRange(range), end))
            return false;
        auto low = text_state.anchor < text_state.cursor ? text_state.anchor : text_state.cursor;
        auto high = text_state.anchor > text_state.cursor ? text_state.anchor : text_state.cursor;
        if (start > low || end < high)
            return false;
        transaction.delete_before = low - start;
        transaction.delete_after = end - high;
        transaction.has_expected = true;
        transaction.expected_text = text_state.text;
        transaction.expected_anchor = text_state.anchor;
        transaction.expected_cursor = text_state.cursor;
        return true;
    }
    void publish(MacosTextTransaction transaction) {
        if (!text_state.enabled || cancelling_text || !is_active() || !callbacks.text)
            return;
        transaction.session = text_state.session;
        callbacks.text(context, transaction);
    }
    void clear_marked() {
        if (!view)
            return;
        [view->marked_ release];
        view->marked_ = nil;
        view->marked_selection_ = NSMakeRange(0, 0);
        view->marked_origin_ = 0;
    }
    void cancel_text() {
        if (!view)
            return;
        if (view->marked_.length && text_state.enabled) {
            MacosTextTransaction value;
            value.has_preedit = true;
            publish(value);
        }
        cancelling_text = true;
        [[view inputContext] discardMarkedText];
        clear_marked();
        cancelling_text = false;
    }
};

namespace {
pthread_mutex_t retired_mutex = PTHREAD_MUTEX_INITIALIZER;
MacosWindow *retired_head {};
void cleanup(MacosWindow *window) {
    auto owner = window->retired_owner;
    auto destroy = window->destroy_owner;
    delete window;
    if (destroy)
        destroy(owner);
}
void dispatch_event(NSEvent *event) {
    if (event.type == NSEventTypeKeyUp && (event.modifierFlags & NSEventModifierFlagCommand)) {
        NSWindow *window = event.window;
        if (!window)
            window = [NSApp keyWindow];
        NSView *content = window.contentView;
        if ([content isKindOfClass:[VuiMacosView class]]) {
            auto *owner = ((VuiMacosView *)content)->data_;
            if (owner && owner->window == window && owner->is_active()) {
                // NSApplication consumes Command key releases before the window receives them.
                [window sendEvent:event];
                return;
            }
        }
    }
    [NSApp sendEvent:event];
}
API_AVAILABLE(macos(10.14))
auto notification_center() -> UNUserNotificationCenter * {
    NSBundle *bundle = [NSBundle mainBundle];
    if (!bundle.bundleIdentifier.length || ![bundle.bundleURL.pathExtension isEqualToString:@"app"])
        return nil;
    return [UNUserNotificationCenter currentNotificationCenter];
}
auto application() -> bool {
    if (![NSThread isMainThread])
        return false;
    static VuiMacosApplicationDelegate *delegate {};
    [NSApplication sharedApplication];
    if (!delegate) {
        delegate = [[VuiMacosApplicationDelegate alloc] init];
        [NSApp setDelegate:delegate];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSMenu *menu = [[[NSMenu alloc] initWithTitle:@""] autorelease];
        NSMenuItem *app = [[[NSMenuItem alloc] initWithTitle:@"" action:nullptr keyEquivalent:@""] autorelease];
        NSMenu *actions = [[[NSMenu alloc] initWithTitle:@""] autorelease];
        [actions addItemWithTitle:@"Close Window" action:@selector(performClose:) keyEquivalent:@"w"];
        [actions addItemWithTitle:@"Quit" action:@selector(terminate:) keyEquivalent:@"q"];
        [app setSubmenu:actions];
        [menu addItem:app];
        [NSApp setMainMenu:menu];
        if (@available(macOS 10.14, *)) {
            UNUserNotificationCenter *center = notification_center();
            if (!center.delegate)
                center.delegate = delegate;
        }
        [NSApp finishLaunching];
    }
    return true;
}
} // namespace

auto macos_on_main_thread() -> bool { return [NSThread isMainThread]; }
void macos_drain_retired() {
    if (!macos_on_main_thread())
        return;
    pthread_mutex_lock(&retired_mutex);
    auto pending = retired_head;
    retired_head = nullptr;
    pthread_mutex_unlock(&retired_mutex);
    while (pending) {
        auto next = pending->retired_next;
        cleanup(pending);
        pending = next;
    }
}
void macos_destroy(MacosWindow *window, void *owner, void (*destroy_owner)(void *)) {
    if (!window) {
        if (destroy_owner)
            destroy_owner(owner);
        return;
    }
    window->retired_owner = owner;
    window->destroy_owner = destroy_owner;
    if (macos_on_main_thread()) {
        cleanup(window);
        macos_drain_retired();
        return;
    }
    pthread_mutex_lock(&retired_mutex);
    window->retired_next = retired_head;
    retired_head = window;
    pthread_mutex_unlock(&retired_mutex);
    dispatch_async_f(dispatch_get_main_queue(), nullptr, [](void *) {
        macos_drain_retired();
    });
}
auto macos_post_empty_event() -> bool {
    @autoreleasepool {
        if (!NSApp)
            return false;
        NSEvent *event = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                            location:NSZeroPoint
                                       modifierFlags:0
                                           timestamp:0
                                        windowNumber:0
                                             context:nil
                                             subtype:0
                                               data1:0
                                               data2:0];
        if (!event)
            return false;
        [NSApp postEvent:event atStart:NO];
        return true;
    }
}
auto macos_open(const char *title, uint32_t width, uint32_t height, MacosDecoration decoration, void *context,
                MacosCallbacks callbacks) -> MacosWindow * {
    if (!macos_on_main_thread() || !title || !width || !height || width > 32768 || height > 32768 ||
        !callbacks.is_active)
        return nullptr;
    macos_drain_retired();
    @autoreleasepool {
        if (!application())
            return nullptr;
        NSString *name = [NSString stringWithUTF8String:title];
        if (!name)
            return nullptr;
        auto data = new (std::nothrow_t {}) MacosWindow;
        if (!data)
            return nullptr;
        data->context = context;
        data->callbacks = callbacks;
        data->decoration = decoration;
        NSWindowStyleMask style =
            NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
        Class window_class = [NSWindow class];
        if (decoration == MacosDecoration::Frameless)
            window_class = [VuiMacosFramelessWindow class];
        else
            style |= NSWindowStyleMaskTitled;
        if (decoration == MacosDecoration::Client)
            style |= NSWindowStyleMaskFullSizeContentView;
        data->window = [[window_class alloc] initWithContentRect:NSMakeRect(0, 0, width, height)
                                                       styleMask:style
                                                         backing:NSBackingStoreBuffered
                                                           defer:NO];
        if (!data->window) {
            delete data;
            return nullptr;
        }
        [data->window setReleasedWhenClosed:NO];
        [data->window setTitle:name];
        [data->window setAcceptsMouseMovedEvents:YES];
        data->hide_system_title_bar();
        if (decoration != MacosDecoration::System)
            [data->window setHasShadow:YES];
        if (decoration == MacosDecoration::Frameless)
            [data->window
                setCollectionBehavior:data->window.collectionBehavior | NSWindowCollectionBehaviorFullScreenPrimary];
        data->view = [[VuiMacosView alloc] initWithFrame:NSMakeRect(0, 0, width, height)];
        data->delegate = [[VuiMacosDelegate alloc] init];
        data->layer = [[CAMetalLayer alloc] init];
        if (!data->view || !data->delegate || !data->layer) {
            delete data;
            return nullptr;
        }
        data->view->data_ = data;
        data->delegate->data_ = data;
        [data->layer setOpaque:YES];
        [data->view setLayer:data->layer];
        [data->view setWantsLayer:YES];
        [data->window setContentView:data->view];
        [data->window setDelegate:data->delegate];
        [[NSNotificationCenter defaultCenter] addObserver:data->delegate
                                                 selector:@selector(displayChanged:)
                                                     name:NSApplicationDidChangeScreenParametersNotification
                                                   object:nil];
        [data->window center];
        [data->window makeFirstResponder:data->view];
        [data->window makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
        data->geometry();
        data->focus(data->window.keyWindow);
        return data;
    }
}
void macos_deactivate(MacosWindow *window) {
    if (!window)
        return;
    if (macos_on_main_thread()) {
        @autoreleasepool {
            window->stop_desktop();
            window->cancel_text();
            window->text_state.enabled = false;
            macos_drain_retired();
        }
    }
}
namespace {
class RuntimeWatch {
    CFFileDescriptorRef descriptor_ {};
    CFRunLoopSourceRef source_ {};

    static void ready(CFFileDescriptorRef, CFOptionFlags, void *) {
        // Leave the kqueue and its completions to the runtime.
        macos_post_empty_event();
    }

  public:
    auto arm(int fd) -> bool {
        descriptor_ = CFFileDescriptorCreate(nullptr, fd, false, ready, nullptr);
        if (!descriptor_)
            return false;
        source_ = CFFileDescriptorCreateRunLoopSource(nullptr, descriptor_, 0);
        if (!source_)
            return false;
        CFRunLoopAddSource(CFRunLoopGetCurrent(), source_, kCFRunLoopDefaultMode);
        CFFileDescriptorEnableCallBacks(descriptor_, kCFFileDescriptorReadCallBack);
        return true;
    }
    ~RuntimeWatch() {
        if (source_) {
            CFRunLoopRemoveSource(CFRunLoopGetCurrent(), source_, kCFRunLoopDefaultMode);
            CFRelease(source_);
        }
        if (descriptor_) {
            CFFileDescriptorInvalidate(descriptor_);
            CFRelease(descriptor_);
        }
    }
};
}
auto macos_pump(uint32_t milliseconds, const int *runtime_fds, size_t count) -> bool {
    if (!macos_on_main_thread() || !NSApp)
        return false;
    macos_drain_retired();
    @autoreleasepool {
        RuntimeWatch first;
        struct AdditionalWatches {
            RuntimeWatch *items {};
            ~AdditionalWatches() { delete[] items; }
        } extra;
        if (milliseconds && count) {
            if (!first.arm(runtime_fds[0]))
                return false;
            if (count > 1) {
                extra.items = new (std::nothrow_t {}) RuntimeWatch[count - 1];
                if (!extra.items)
                    return false;
                for (size_t i = 1; i < count; ++i)
                    if (!extra.items[i - 1].arm(runtime_fds[i]))
                        return false;
            }
        }
        NSDate *until =
            milliseconds ? [NSDate dateWithTimeIntervalSinceNow:double(milliseconds) / 1000] : [NSDate distantPast];
        NSEvent *event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                            untilDate:until
                                               inMode:NSDefaultRunLoopMode
                                              dequeue:YES];
        if (event)
            dispatch_event(event);
        for (unsigned count {}; count < 4096; ++count) {
            event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                       untilDate:[NSDate distantPast]
                                          inMode:NSDefaultRunLoopMode
                                         dequeue:YES];
            if (!event)
                break;
            dispatch_event(event);
        }
        [NSApp updateWindows];
        return true;
    }
}
auto macos_synchronize(MacosWindow *window) -> bool {
    if (!window || !macos_pump(0))
        return false;
    @autoreleasepool {
        window->geometry();
    }
    return true;
}
auto macos_metal_layer(const MacosWindow *window) -> const void * { return window ? window->layer : nullptr; }
auto macos_resize(MacosWindow *window, uint32_t width, uint32_t height) -> bool {
    if (!macos_on_main_thread() || !window || !width || !height || width > 32768 || height > 32768)
        return false;
    @autoreleasepool {
        [window->window setContentSize:NSMakeSize(width, height)];
        window->geometry();
    }
    return true;
}
auto macos_set_minimum_size(MacosWindow *window, uint32_t width, uint32_t height) -> bool {
    if (!macos_on_main_thread() || !window || width > 32768 || height > 32768)
        return false;
    @autoreleasepool {
        [window->window setContentMinSize:NSMakeSize(width, height)];
    }
    return true;
}
auto macos_set_position(MacosWindow *window, double x, double y) -> bool {
    if (!macos_on_main_thread() || !window || !isfinite(x) || !isfinite(y))
        return false;
    @autoreleasepool {
        auto content = [window->window contentRectForFrameRect:window->window.frame];
        content.origin = NSMakePoint(x, screen_top() - y - content.size.height);
        [window->window setFrameOrigin:[window->window frameRectForContentRect:content].origin];
        window->geometry();
    }
    return true;
}
auto macos_set_fullscreen(MacosWindow *window, bool enabled) -> bool {
    if (!macos_on_main_thread() || !window)
        return false;
    @autoreleasepool {
        if (window->dimensions.fullscreen != enabled)
            [window->window toggleFullScreen:nil];
    }
    return true;
}
auto macos_set_maximized(MacosWindow *window, bool enabled) -> bool {
    if (!macos_on_main_thread() || !window || window->dimensions.fullscreen)
        return false;
    @autoreleasepool {
        if (bool(window->window.zoomed) != enabled)
            [window->window zoom:nil];
        window->geometry();
        return window->dimensions.maximized == enabled;
    }
}
auto macos_minimize(MacosWindow *window) -> bool {
    if (!macos_on_main_thread() || !window)
        return false;
    @autoreleasepool {
        [window->window miniaturize:nil];
        window->geometry();
    }
    return true;
}
auto macos_restore(MacosWindow *window) -> bool {
    if (!macos_on_main_thread() || !window)
        return false;
    @autoreleasepool {
        [window->window deminiaturize:nil];
        window->geometry();
    }
    return true;
}
auto macos_displays(MacosWindow *window, void *context, void (*emit)(void *, const MacosDisplay &)) -> bool {
    if (!macos_on_main_thread() || !window || !emit)
        return false;
    @autoreleasepool {
        auto top = screen_top();
        for (NSScreen *screen in [NSScreen screens]) {
            NSNumber *number = screen.deviceDescription[@"NSScreenNumber"];
            auto id = CGDirectDisplayID(number.unsignedIntValue);
            if (!id)
                continue;
            auto frame = screen.frame, usable = screen.visibleFrame;
            MacosDisplay info;
            info.id = id;
            info.x = frame.origin.x;
            info.y = top - NSMaxY(frame);
            info.width = frame.size.width;
            info.height = frame.size.height;
            info.usable_x = usable.origin.x;
            info.usable_y = top - NSMaxY(usable);
            info.usable_width = usable.size.width;
            info.usable_height = usable.size.height;
            info.pixel_width = uint32_t(CGDisplayPixelsWide(id));
            info.pixel_height = uint32_t(CGDisplayPixelsHigh(id));
            auto mode = CGDisplayCopyDisplayMode(id);
            if (mode) {
                auto rate = CGDisplayModeGetRefreshRate(mode);
                if (isfinite(rate) && rate > 0)
                    info.refresh_hz = rate;
                CGDisplayModeRelease(mode);
            }
            emit(context, info);
        }
    }
    return true;
}
auto macos_set_text_input(MacosWindow *window, const MacosTextState &state) -> bool {
    if (!macos_on_main_thread() || !window)
        return false;
    @autoreleasepool {
        NSString *source = state.surrounding_present ? native_string(state.surrounding) : @"";
        if (!source || (state.enabled && (!state.session || native_offset(source, state.anchor) == NSNotFound ||
                                          native_offset(source, state.cursor) == NSNotFound)))
            return false;
        if (state.reset || !state.enabled || !window->text_state.enabled || state.session != window->text_state.session)
            window->cancel_text();
        [source retain];
        [window->surrounding release];
        window->surrounding = source;
        window->text_state = state;
        window->text_state.surrounding = {};
        [[window->view inputContext] invalidateCharacterCoordinates];
    }
    return true;
}
auto macos_write_clipboard(MacosWindow *window, MacosBytes text) -> bool {
    if (!macos_on_main_thread() || !window)
        return false;
    @autoreleasepool {
        NSString *value = native_string(text);
        if (!value)
            return false;
        NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
        [pasteboard clearContents];
        return [pasteboard setString:value forType:NSPasteboardTypeString];
    }
}
void macos_watch_appearance(MacosWindow *window) {
    @autoreleasepool {
        if (window->watching_appearance)
            return;
        window->watching_appearance = true;
        [[NSNotificationCenter defaultCenter] addObserver:window->delegate
                                                 selector:@selector(appearanceChanged:)
                                                     name:NSSystemColorsDidChangeNotification
                                                   object:nil];
        [[[NSWorkspace sharedWorkspace] notificationCenter] addObserver:window->delegate
                                                               selector:@selector(appearanceChanged:)
                                                                   name:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
                                                                 object:nil];
        window->appearance_changed();
    }
}

namespace {
auto extension_for_glob(NSString *pattern) -> NSString * {
    if (![pattern hasPrefix:@"*."] || pattern.length <= 2)
        return nil;
    NSMutableString *extension = [NSMutableString string];
    for (NSUInteger i = 2; i < pattern.length; ++i) {
        auto c = [pattern characterAtIndex:i];
        // Case pairs such as *.[zZ][iI][pP] describe one case-insensitive extension.
        if (c == '[' && i + 3 < pattern.length && [pattern characterAtIndex:i + 3] == ']') {
            c = [pattern characterAtIndex:i + 1];
            auto other = [pattern characterAtIndex:i + 2];
            if ((c ^ other) != 32 || (c | 32) < 'a' || (c | 32) > 'z')
                return nil;
            i += 3;
        }
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
              c == '_' || c == '+'))
            return nil;
        [extension appendFormat:@"%C", c];
    }
    return extension.lowercaseString;
}
API_AVAILABLE(macos(11.0))
auto configure_filters(NSSavePanel *panel, VuiMacosDelegate *delegate, const MacosChooser &options) -> MacosStatus {
    NSPopUpButton *menu = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
    auto *patterns = options.patterns;
    for (size_t i {}; i < options.count; ++i) {
        const auto &filter = options.filters[i];
        NSMutableArray<UTType *> *types = [NSMutableArray array];
        bool all = false;
        for (size_t index {}; index < filter.count; ++index, ++patterns) {
            NSString *pattern = native_string(patterns->value);
            if (!pattern.length)
                return MacosStatus::InvalidArgument;
            if (!patterns->mime && [pattern isEqualToString:@"*"]) {
                all = true;
                continue;
            }
            UTType *type = nil;
            if (patterns->mime)
                type = [UTType typeWithMIMEType:pattern];
            else if (NSString *extension = extension_for_glob(pattern))
                type = [UTType typeWithFilenameExtension:extension];
            if (!type)
                return MacosStatus::Unsupported;
            [types addObject:type];
        }
        NSString *name = native_string(filter.label);
        if (!name || !filter.count)
            return MacosStatus::InvalidArgument;
        NSMenuItem *item = [[[NSMenuItem alloc] initWithTitle:name action:nullptr keyEquivalent:@""] autorelease];
        item.representedObject = all ? @[] : types;
        [menu.menu addItem:item];
    }
    [menu selectItemAtIndex:0];
    panel.allowedContentTypes = menu.selectedItem.representedObject;
    if (options.count > 1) {
        [menu sizeToFit];
        menu.target = delegate;
        menu.action = @selector(fileFilterChanged:);
        panel.accessoryView = menu;
        if ([panel isKindOfClass:[NSOpenPanel class]])
            ((NSOpenPanel *)panel).accessoryViewDisclosed = YES;
    }
    return MacosStatus::Success;
}
template <typename Emit>
auto emit_urls(NSArray<NSURL *> *urls, Emit emit) -> bool {
    if (!urls.count)
        return false;
    auto *values = new (std::nothrow_t {}) MacosBytes[urls.count];
    if (!values)
        return false;
    for (NSUInteger i {}; i < urls.count; ++i)
        values[i] = bytes([urls[i].absoluteString dataUsingEncoding:NSUTF8StringEncoding]);
    bool accepted = emit(values, urls.count);
    delete[] values;
    return accepted;
}
void finish_files(MacosWindow *window, uint64_t request, NSSavePanel *panel, NSModalResponse response) {
    if (!window || !window->is_active() || window->requests[@(request)] != panel)
        return;
    [window->requests removeObjectForKey:@(request)];
    window->chooser = nil;
    auto emit = window->callbacks.files;
    if (response != NSModalResponseOK) {
        auto status = response == NSModalResponseCancel ? MacosStatus::Cancelled : MacosStatus::Failed;
        emit(window->context, request, status, nullptr, 0);
        return;
    }
    NSArray<NSURL *> *urls = [panel isKindOfClass:[NSOpenPanel class]] ? ((NSOpenPanel *)panel).URLs
                             : panel.URL                               ? @[ panel.URL ]
                                                                       : @[];
    if (!emit_urls(urls, [&](const MacosBytes *values, size_t count) {
            emit(window->context, request, MacosStatus::Success, values, count);
            return true;
        }))
        emit(window->context, request, MacosStatus::Failed, nullptr, 0);
}
} // namespace

auto macos_choose_files(MacosWindow *window, uint64_t request, const MacosChooser &options) -> MacosStatus {
    @autoreleasepool {
        if (window->chooser || window->context_menu || window->window.attachedSheet || !window->can_request(request))
            return MacosStatus::Busy;
        NSSavePanel *panel = nil;
        if (options.save) {
            panel = [NSSavePanel savePanel];
            if (options.current_name.size)
                panel.nameFieldStringValue = native_string(options.current_name);
        } else {
            NSOpenPanel *open = [NSOpenPanel openPanel];
            open.canChooseDirectories = options.directory;
            open.canChooseFiles = !options.directory;
            open.allowsMultipleSelection = options.multiple;
            panel = open;
        }
        if (!panel)
            return MacosStatus::Failed;
        if (options.title.size)
            panel.message = native_string(options.title);
        if (options.accept_label.size)
            panel.prompt = native_string(options.accept_label);
        if (options.current_folder.size) {
            NSString *folder = native_string(options.current_folder);
            if (!folder.isAbsolutePath)
                return MacosStatus::InvalidArgument;
            panel.directoryURL = [NSURL fileURLWithPath:folder isDirectory:YES];
        }
        VuiMacosDelegate *delegate = window->delegate;
        if (options.count) {
            if (options.directory)
                return MacosStatus::Unsupported;
            if (@available(macOS 11.0, *)) {
                auto result = configure_filters(panel, delegate, options);
                if (result != MacosStatus::Success)
                    return result;
            } else {
                return MacosStatus::Unsupported;
            }
        }
        window->chooser = panel;
        window->requests[@(request)] = panel;
        [panel beginSheetModalForWindow:window->window
                      completionHandler:^(NSModalResponse response) {
                        finish_files(delegate->data_, request, panel, response);
                      }];
        return MacosStatus::Success;
    }
}

namespace {
void finish_open(MacosWindow *window, uint64_t request, NSObject *token, MacosStatus status) {
    if (!window || !window->is_active() || window->requests[@(request)] != token)
        return;
    [window->requests removeObjectForKey:@(request)];
    window->callbacks.opened(window->context, request, status);
}
void open_item(VuiMacosDelegate *delegate, uint64_t request, NSObject *token, MacosOpen action, NSURL *url) {
    auto *window = delegate->data_;
    if (!window || !window->is_active() || window->requests[@(request)] != token)
        return;
    NSWorkspace *workspace = [NSWorkspace sharedWorkspace];
    if (action == MacosOpen::Folder || action == MacosOpen::Reveal) {
        bool opened = action == MacosOpen::Folder ? [workspace selectFile:nil inFileViewerRootedAtPath:url.path]
                                                  : [workspace selectFile:url.path inFileViewerRootedAtPath:@""];
        finish_open(delegate->data_, request, token, opened ? MacosStatus::Success : MacosStatus::Failed);
    } else if (@available(macOS 10.15, *)) {
        [workspace openURL:url
                configuration:[NSWorkspaceOpenConfiguration configuration]
            completionHandler:^(NSRunningApplication *, NSError *error) {
              auto status = !error                               ? MacosStatus::Success
                            : error.code == NSUserCancelledError ? MacosStatus::Cancelled
                                                                 : MacosStatus::Failed;
              dispatch_async(dispatch_get_main_queue(), ^{
                finish_open(delegate->data_, request, token, status);
              });
            }];
    } else {
        bool opened = [workspace openURL:url];
        finish_open(delegate->data_, request, token, opened ? MacosStatus::Success : MacosStatus::Failed);
    }
}
} // namespace

auto macos_open_item(MacosWindow *window, uint64_t request, MacosOpen action, MacosBytes value) -> MacosStatus {
    @autoreleasepool {
        if (!window->can_request(request))
            return MacosStatus::Busy;
        NSString *text = native_string(value);
        if (!text.length)
            return MacosStatus::InvalidArgument;
        NSURL *url = action == MacosOpen::Uri ? [NSURL URLWithString:text]
                                              : [NSURL fileURLWithPath:text isDirectory:action == MacosOpen::Folder];
        if (!url || (action == MacosOpen::Uri && (!url.scheme.length || url.isFileURL)))
            return MacosStatus::InvalidArgument;
        NSObject *token = [[[NSObject alloc] init] autorelease];
        window->requests[@(request)] = token;
        VuiMacosDelegate *delegate = window->delegate;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
          @autoreleasepool {
              auto status = MacosStatus::Success;
              if (action != MacosOpen::Uri) {
                  BOOL directory = NO;
                  if (![[NSFileManager defaultManager] fileExistsAtPath:text isDirectory:&directory])
                      status = MacosStatus::Failed;
                  else if (action != MacosOpen::Reveal && bool(directory) != (action == MacosOpen::Folder))
                      status = MacosStatus::InvalidArgument;
              }
              dispatch_async(dispatch_get_main_queue(), ^{
                if (status != MacosStatus::Success)
                    finish_open(delegate->data_, request, token, status);
                else
                    open_item(delegate, request, token, action, url);
              });
          }
        });
        return MacosStatus::Success;
    }
}
void macos_set_file_drop(MacosWindow *window, bool enabled) {
    @autoreleasepool {
        if (window->file_drop == enabled)
            return;
        window->file_drop = enabled;
        if (enabled)
            [window->view registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
        else
            [window->view unregisterDraggedTypes];
    }
}
namespace {
auto make_menu(VuiMacosDelegate *target, MacosMenu options) -> NSMenu * {
    NSMenu *menu = [[[NSMenu alloc] initWithTitle:@""] autorelease];
    menu.autoenablesItems = NO;
    for (size_t i {}; i < options.count; ++i) {
        const auto &item = options.items[i];
        if (!item.action) {
            [menu addItem:[NSMenuItem separatorItem]];
            continue;
        }
        NSString *label = native_string(item.label);
        if (!label.length)
            return nil;
        NSMenuItem *entry = [menu addItemWithTitle:label action:@selector(menuClicked:) keyEquivalent:@""];
        entry.target = target;
        entry.representedObject = @(item.action);
        entry.enabled = item.enabled;
        entry.state = item.checked ? NSControlStateValueOn : NSControlStateValueOff;
    }
    return menu;
}
} // namespace
auto macos_set_tray(MacosWindow *window, MacosBytes title, MacosBytes icon, MacosMenu options) -> MacosStatus {
    @autoreleasepool {
        NSString *label = native_string(title);
        NSMenu *menu = make_menu(window->delegate, options);
        if (!label.length || !menu)
            return MacosStatus::InvalidArgument;
        if (!window->tray)
            window->tray = [[[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength] retain];
        NSStatusBarButton *button = window->tray.button;
        if (!button) {
            macos_remove_tray(window);
            return MacosStatus::Failed;
        }
        NSImage *image = nil;
        NSString *name = native_string(icon);
        if (name.length) {
            image = [[[NSImage imageNamed:name] copy] autorelease];
            if (image)
                image.size = NSMakeSize(18, 18);
            if (@available(macOS 11.0, *)) {
                if (!image)
                    image = [NSImage imageWithSystemSymbolName:name accessibilityDescription:label];
            }
        }
        button.image = image;
        button.imagePosition = image ? NSImageOnly : NSNoImage;
        button.title = image ? @"" : label;
        button.toolTip = label;
        button.target = window->delegate;
        button.action = @selector(trayClicked:);
        [button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];
        [window->tray_menu cancelTracking];
        [window->tray_menu release];
        window->tray_menu = [menu retain];
        return MacosStatus::Success;
    }
}
void macos_remove_tray(MacosWindow *window) {
    @autoreleasepool {
        if (!window->tray)
            return;
        window->tray.button.target = nil;
        window->tray.button.action = nullptr;
        [window->tray_menu cancelTracking];
        [window->tray_menu release];
        window->tray_menu = nil;
        [[NSStatusBar systemStatusBar] removeStatusItem:window->tray];
        [window->tray release];
        window->tray = nil;
    }
}
auto macos_show_menu(MacosWindow *window, uint64_t request, double x, double y, MacosMenu options) -> MacosStatus {
    @autoreleasepool {
        if (window->context_menu || window->chooser || window->window.attachedSheet || !window->can_request(request))
            return MacosStatus::Busy;
        VuiMacosDelegate *delegate = window->delegate;
        NSMenu *menu = make_menu(delegate, options);
        if (!menu)
            return MacosStatus::InvalidArgument;
        window->requests[@(request)] = menu;
        window->context_menu = menu;
        window->menu_action = 0;
        dispatch_async(dispatch_get_main_queue(), ^{
          auto *owner = delegate->data_;
          if (!owner || !owner->is_active() || owner->context_menu != menu)
              return;
          [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(x, y) inView:owner->view];
          owner = delegate->data_;
          if (!owner || !owner->is_active() || owner->context_menu != menu)
              return;
          owner->context_menu = nil;
          [owner->requests removeObjectForKey:@(request)];
          owner->callbacks.menu(owner->context, request, owner->menu_action);
        });
        return MacosStatus::Success;
    }
}
namespace {
// Carbon targets the application. Native tokens must not alias window-local IDs or queued, retired keys.
struct HotKey {
    MacosWindow *owner;
    uint64_t shortcut;
    UInt32 token;
    EventHotKeyRef key {};
    HotKey *next {};
};
HotKey *hotkeys {};
EventHandlerRef hotkey_handler {};
UInt32 next_token { 1 };
constexpr OSType hotkey_signature = 0x56756948; // VuiH
auto hotkey_pressed(EventHandlerCallRef, EventRef event, void *) -> OSStatus {
    EventHotKeyID id {};
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, nullptr, sizeof(id), nullptr, &id) != noErr ||
        id.signature != hotkey_signature)
        return eventNotHandledErr;
    for (auto *entry = hotkeys; entry; entry = entry->next) {
        if (id.id != entry->token)
            continue;
        auto *window = entry->owner;
        if (window->is_active())
            window->callbacks.shortcut(window->context, entry->shortcut);
        return noErr;
    }
    return eventNotHandledErr;
}
void release_handler_if_idle() {
    if (!hotkeys && hotkey_handler && RemoveEventHandler(hotkey_handler) == noErr)
        hotkey_handler = nullptr;
}
auto remove_hotkeys(MacosWindow *window, uint64_t shortcut) -> MacosStatus {
    bool removed {};
    auto **link = &hotkeys;
    while (*link) {
        auto *entry = *link;
        if (entry->owner != window || (shortcut && entry->shortcut != shortcut)) {
            link = &entry->next;
            continue;
        }
        if (UnregisterEventHotKey(entry->key) != noErr && shortcut)
            return MacosStatus::Failed;
        *link = entry->next;
        delete entry;
        removed = true;
    }
    release_handler_if_idle();
    return removed ? MacosStatus::Success : MacosStatus::InvalidArgument;
}
void remove_shortcuts(MacosWindow *window) {
    remove_hotkeys(window, 0);
}
} // namespace
auto macos_register_shortcut(MacosWindow *window, uint64_t shortcut, unsigned keycode, bool shift, bool control, bool alt, bool meta) -> MacosStatus {
    for (auto *entry = hotkeys; entry; entry = entry->next)
        if (entry->owner == window && entry->shortcut == shortcut)
            return MacosStatus::Busy;
    if (!next_token)
        return MacosStatus::Failed;
    auto *entry = new (std::nothrow_t {}) HotKey { window, shortcut, next_token++ };
    if (!entry)
        return MacosStatus::Failed;
    EventTypeSpec type { kEventClassKeyboard, kEventHotKeyPressed };
    auto target = GetApplicationEventTarget();
    if (!hotkey_handler && InstallEventHandler(target, hotkey_pressed, 1, &type, nullptr, &hotkey_handler) != noErr) {
        delete entry;
        return MacosStatus::Failed;
    }
    UInt32 flags = (shift ? shiftKey : 0) | (control ? controlKey : 0) | (alt ? optionKey : 0) | (meta ? cmdKey : 0);
    EventHotKeyID id { hotkey_signature, entry->token };
    auto status = RegisterEventHotKey(keycode, flags, id, target, 0, &entry->key);
    if (status != noErr) {
        delete entry;
        release_handler_if_idle();
        return status == eventHotKeyExistsErr ? MacosStatus::Busy : MacosStatus::Failed;
    }
    entry->next = hotkeys;
    hotkeys = entry;
    return MacosStatus::Success;
}
auto macos_unregister_shortcut(MacosWindow *window, uint64_t shortcut) -> MacosStatus {
    return remove_hotkeys(window, shortcut);
}
namespace {
void finish_notification(VuiNotificationTarget *target, uint64_t request, MacosStatus status) {
    if (!target->callback_ || ![target->pending_ containsObject:@(request)])
        return;
    [target->pending_ removeObject:@(request)];
    target->callback_(target->context_, request, status);
}
} // namespace
void MacosNotifications::close() {
    auto *target = static_cast<VuiNotificationTarget *>(state);
    if (target) {
        target->callback_ = nullptr;
        target->context_ = nullptr;
        [target release];
        state = nullptr;
    }
}
auto macos_notify(MacosWindow *window, uint64_t request, MacosBytes title, MacosBytes body) -> MacosStatus {
    return window->notifications.send(window->context, window->callbacks.notification, request, title, body);
}
auto MacosNotifications::send(void *context, void (*callback)(void *, uint64_t, MacosStatus), uint64_t request,
                              MacosBytes title, MacosBytes body) -> MacosStatus {
    @autoreleasepool {
        if (@available(macOS 10.14, *)) {
            UNUserNotificationCenter *center = notification_center();
            if (!center)
                return MacosStatus::Unsupported;
            if (!state)
                state = [[VuiNotificationTarget alloc] init];
            auto *target = static_cast<VuiNotificationTarget *>(state);
            if (!target || !callback)
                return MacosStatus::Failed;
            target->context_ = context;
            target->callback_ = callback;
            if (target->pending_.count >= 32 || [target->pending_ containsObject:@(request)])
                return MacosStatus::Busy;
            UNMutableNotificationContent *content = [[[UNMutableNotificationContent alloc] init] autorelease];
            NSString *headline = native_string(title);
            NSString *message = native_string(body);
            if (!headline.length || !message)
                return MacosStatus::InvalidArgument;
            content.title = headline;
            content.body = message;
            UNNotificationRequest *item = [UNNotificationRequest requestWithIdentifier:[target identifier:request] content:content trigger:nil];
            if (!target->pending_ || !item)
                return MacosStatus::Failed;
            [target->pending_ addObject:@(request)];
            [center requestAuthorizationWithOptions:UNAuthorizationOptionAlert
                                  completionHandler:^(BOOL granted, NSError *error) {
                                    dispatch_async(dispatch_get_main_queue(), ^{
                                      if (error || !granted) {
                                          finish_notification(target, request, error ? MacosStatus::Failed : MacosStatus::Cancelled);
                                          return;
                                      }
                                      if (!target->callback_)
                                          return;
                                      [center addNotificationRequest:item
                                               withCompletionHandler:^(NSError *failure) {
                                                 dispatch_async(dispatch_get_main_queue(), ^{
                                                   finish_notification(target, request, failure ? MacosStatus::Failed : MacosStatus::Success);
                                                 });
                                               }];
                                    });
                                  }];
            return MacosStatus::Success;
        }
        return MacosStatus::Unsupported;
    }
}
auto macos_remove_notification(MacosWindow *window, uint64_t id) -> MacosStatus {
    return window->notifications.remove(id);
}
auto MacosNotifications::remove(uint64_t id) -> MacosStatus {
    @autoreleasepool {
        UNUserNotificationCenter *center = notification_center();
        if (!center)
            return MacosStatus::Unsupported;
        auto *target = static_cast<VuiNotificationTarget *>(state);
        if (!target)
            return MacosStatus::Success;
        if ([target->pending_ containsObject:@(id)])
            return MacosStatus::Busy;
        NSArray *ids = @[ [target identifier:id] ];
        [center removePendingNotificationRequestsWithIdentifiers:ids];
        [center removeDeliveredNotificationsWithIdentifiers:ids];
        return MacosStatus::Success;
    }
}
auto macos_cancel_request(MacosWindow *window, uint64_t request) -> bool {
    @autoreleasepool {
        NSObject *token = window->requests[@(request)];
        if (!token)
            return false;
        if ([token isKindOfClass:[VuiDesktopRequest class]]) {
            if (((VuiDesktopRequest *)token)->printing_)
                return false;
            [(VuiDesktopRequest *)token finish:MacosStatus::Cancelled];
        } else if (token == window->context_menu) {
            NSMenu *menu = [[window->context_menu retain] autorelease];
            window->context_menu = nil;
            [window->requests removeObjectForKey:@(request)];
            [menu cancelTracking];
            window->callbacks.menu(window->context, request, 0);
        } else if (token == window->chooser) {
            NSSavePanel *panel = [[window->chooser retain] autorelease];
            window->chooser = nil;
            [window->requests removeObjectForKey:@(request)];
            [panel cancel:nil];
            window->callbacks.files(window->context, request, MacosStatus::Cancelled, nullptr, 0);
        } else {
            finish_open(window, request, token, MacosStatus::Cancelled);
        }
        return true;
    }
}
} // namespace ffi

#include "desktop.inc"

@implementation VuiMacosFramelessWindow
- (BOOL)canBecomeKeyWindow {
    return YES;
}
- (BOOL)canBecomeMainWindow {
    return YES;
}
- (void)performClose:(id)sender {
    id<NSWindowDelegate> delegate = self.delegate;
    if (![delegate respondsToSelector:@selector(windowShouldClose:)] || [delegate windowShouldClose:self])
        [self close];
}
@end

@implementation VuiMacosApplicationDelegate
- (void)userNotificationCenter:(UNUserNotificationCenter *)center
       willPresentNotification:(UNNotification *)notification
         withCompletionHandler:(void (^)(UNNotificationPresentationOptions))completion {
    if (@available(macOS 11.0, *))
        completion(UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList);
    else
        completion(UNNotificationPresentationOptionAlert);
}
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)sender {
    for (NSWindow *window in sender.windows)
        if ([window.delegate isKindOfClass:[VuiMacosDelegate class]])
            [window.delegate windowShouldClose:window];
    return NSTerminateCancel;
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    return NO;
}
@end

@implementation VuiMacosDelegate
- (void)trayClicked:(NSStatusBarButton *)sender {
    if (!data_ || !data_->is_active() || data_->tray.button != sender)
        return;
    NSEvent *event = NSApp.currentEvent;
    if (event.type == NSEventTypeRightMouseUp || (event.modifierFlags & NSEventModifierFlagControl)) {
        NSMenu *menu = [[data_->tray_menu retain] autorelease];
        if (menu.numberOfItems)
            [NSMenu popUpContextMenu:menu withEvent:event forView:sender];
        return;
    }
    data_->callbacks.tray(data_->context, 0);
}
- (void)menuClicked:(NSMenuItem *)sender {
    if (!data_ || !data_->is_active() || !sender.enabled)
        return;
    uint64_t action = [sender.representedObject unsignedLongLongValue];
    if (sender.menu == data_->tray_menu)
        data_->callbacks.tray(data_->context, action);
    else if (sender.menu == data_->context_menu)
        data_->menu_action = action;
}
- (void)appearanceChanged:(NSNotification *)notification {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (self->data_)
          self->data_->appearance_changed();
    });
}
- (void)fileFilterChanged:(NSPopUpButton *)sender {
    if (@available(macOS 11.0, *)) {
        if (data_ && data_->chooser && sender == data_->chooser.accessoryView)
            data_->chooser.allowedContentTypes = sender.selectedItem.representedObject;
    }
}
- (BOOL)windowShouldClose:(NSWindow *)sender {
    if (data_ && data_->is_active()) {
        ffi::MacosEvent event;
        event.kind = ffi::MacosEventKind::Close;
        data_->emit(event);
        // A Dock quit can arrive while AppKit is waiting for the next NSEvent.
        ffi::macos_post_empty_event();
    }
    return NO;
}
- (void)windowDidResize:(NSNotification *)notification {
    if (data_)
        data_->geometry();
}
- (void)windowDidMove:(NSNotification *)notification {
    if (data_)
        data_->geometry();
}
- (void)windowDidChangeBackingProperties:(NSNotification *)notification {
    if (data_)
        data_->geometry();
}
- (void)windowDidMiniaturize:(NSNotification *)notification {
    if (data_)
        data_->geometry();
}
- (void)windowDidDeminiaturize:(NSNotification *)notification {
    if (data_)
        data_->geometry();
}
- (void)windowDidChangeOcclusionState:(NSNotification *)notification {
    if (data_)
        data_->geometry();
}
- (void)windowDidEnterFullScreen:(NSNotification *)notification {
    if (data_)
        data_->geometry();
}
- (void)windowDidExitFullScreen:(NSNotification *)notification {
    if (!data_)
        return;
    data_->hide_system_title_bar();
    data_->geometry();
}
- (void)windowDidBecomeKey:(NSNotification *)notification {
    if (data_)
        data_->focus(true);
}
- (void)windowDidResignKey:(NSNotification *)notification {
    if (data_)
        data_->focus(false);
}
- (void)windowDidExpose:(NSNotification *)notification {
    if (data_) {
        ffi::MacosEvent event;
        event.kind = ffi::MacosEventKind::Redraw;
        data_->emit(event);
    }
}
- (void)displayChanged:(NSNotification *)notification {
    if (data_)
        data_->geometry();
}
@end

@implementation VuiMacosView
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    if (!data_ || !data_->file_drop || !data_->is_active() || !(sender.draggingSourceOperationMask & NSDragOperationCopy))
        return NSDragOperationNone;
    return [sender.draggingPasteboard canReadObjectForClasses:@[ [NSURL class] ]
                                                      options:@{ NSPasteboardURLReadingFileURLsOnlyKey : @YES }]
               ? NSDragOperationCopy
               : NSDragOperationNone;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    if ([self draggingEntered:sender] != NSDragOperationCopy)
        return NO;
    NSArray<NSURL *> *urls = [sender.draggingPasteboard readObjectsForClasses:@[ [NSURL class] ]
                                                                      options:@{ NSPasteboardURLReadingFileURLsOnlyKey : @YES }];
    if (urls.count > 4096)
        return NO;
    NSPoint point = [self convertPoint:sender.draggingLocation fromView:nil];
    return ffi::emit_urls(urls, [&](const ffi::MacosBytes *values, size_t count) {
        return data_ && data_->file_drop && data_->is_active() &&
               data_->callbacks.drop(data_->context, point.x, point.y, values, count);
    });
}
- (void)viewDidChangeEffectiveAppearance {
    [super viewDidChangeEffectiveAppearance];
    if (data_)
        data_->appearance_changed();
}
- (BOOL)isFlipped {
    return YES;
}
- (BOOL)acceptsFirstResponder {
    return YES;
}
- (BOOL)acceptsFirstMouse:(NSEvent *)event {
    return YES;
}
- (void)dealloc {
    [tracking_ release];
    [marked_ release];
    [super dealloc];
}
- (void)updateTrackingAreas {
    if (tracking_) {
        [self removeTrackingArea:tracking_];
        [tracking_ release];
    }
    tracking_ = [[NSTrackingArea alloc] initWithRect:self.bounds
                                             options:NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved |
                                                     NSTrackingActiveAlways | NSTrackingInVisibleRect
                                               owner:self
                                            userInfo:nil];
    [self addTrackingArea:tracking_];
    [super updateTrackingAreas];
}
- (void)mouseMoved:(NSEvent *)event {
    if (data_)
        data_->pointer(event, ffi::MacosEventKind::Move);
}
- (void)mouseDragged:(NSEvent *)event {
    if (data_ && data_->window_drag_press)
        data_->drag_window(event);
    else if (data_)
        [self mouseMoved:event];
}
- (void)rightMouseDragged:(NSEvent *)event {
    [self mouseMoved:event];
}
- (void)otherMouseDragged:(NSEvent *)event {
    [self mouseMoved:event];
}
- (void)mouseDown:(NSEvent *)event {
    if (data_ && !data_->begin_window_move(event))
        data_->pointer(event, ffi::MacosEventKind::Down);
}
- (void)rightMouseDown:(NSEvent *)event {
    [self mouseDown:event];
}
- (void)otherMouseDown:(NSEvent *)event {
    [self mouseDown:event];
}
- (void)mouseUp:(NSEvent *)event {
    if (!data_)
        return;
    if (data_->end_window_move(event))
        return;
    data_->pointer(event, ffi::MacosEventKind::Up);
}
- (void)rightMouseUp:(NSEvent *)event {
    [self mouseUp:event];
}
- (void)otherMouseUp:(NSEvent *)event {
    [self mouseUp:event];
}
- (void)mouseEntered:(NSEvent *)event {
    if (data_) {
        data_->pointer_inside = true;
        data_->pointer(event, ffi::MacosEventKind::Enter);
    }
}
- (void)mouseExited:(NSEvent *)event {
    if (data_)
        data_->pointer(event, ffi::MacosEventKind::Leave);
}
- (void)scrollWheel:(NSEvent *)native {
    if (!data_)
        return;
    auto point = [self convertPoint:native.locationInWindow fromView:nil];
    ffi::MacosEvent event;
    event.kind = ffi::MacosEventKind::Wheel;
    event.x = point.x;
    event.y = point.y;
    event.modifiers = ffi::modifiers(native.modifierFlags);
    event.delta_x = -native.scrollingDeltaX;
    event.delta_y = -native.scrollingDeltaY;
    event.precise = native.hasPreciseScrollingDeltas;
    event.phase = ffi::phase(native.phase);
    if (native.momentumPhase != NSEventPhaseNone) {
        event.momentum = 1;
        event.phase = ffi::phase(native.momentumPhase);
    } else if (native.phase != NSEventPhaseNone)
        event.momentum = 0;
    data_->emit(event, native);
}
- (void)keyDown:(NSEvent *)native {
    if (!data_ || !data_->is_active())
        return;
    ffi::MacosEvent event;
    event.kind = ffi::MacosEventKind::KeyDown;
    event.keycode = native.keyCode;
    event.repeat = [native isARepeat];
    event.modifiers = ffi::modifiers(native.modifierFlags);
    data_->emit(event, native);
    if (native.keyCode == 53 && marked_.length) {
        data_->cancel_text();
        return;
    }
    if (data_->text_state.enabled && !(event.modifiers & (2 | 8)))
        [self interpretKeyEvents:@[ native ]];
}
- (void)keyUp:(NSEvent *)native {
    if (!data_)
        return;
    ffi::MacosEvent event;
    event.kind = ffi::MacosEventKind::KeyUp;
    event.keycode = native.keyCode;
    event.modifiers = ffi::modifiers(native.modifierFlags);
    data_->emit(event, native);
}
- (BOOL)performKeyEquivalent:(NSEvent *)event {
    if ((event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl)) &&
        !(event.keyCode == 12 && (event.modifierFlags & NSEventModifierFlagCommand))) {
        [self keyDown:event];
        return YES;
    }
    return [super performKeyEquivalent:event];
}
- (BOOL)hasMarkedText {
    return marked_.length != 0;
}
- (NSRange)markedRange {
    return marked_.length ? NSMakeRange(marked_origin_, marked_.length) : NSMakeRange(NSNotFound, 0);
}
- (NSRange)selectedRange {
    if (marked_.length)
        return NSMakeRange(marked_origin_ + marked_selection_.location, marked_selection_.length);
    return data_ ? data_->selected() : NSMakeRange(NSNotFound, 0);
}
- (NSArray<NSAttributedStringKey> *)validAttributesForMarkedText {
    return @[];
}
- (NSAttributedString *)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)actual {
    if (!data_ || range.location == NSNotFound || range.length > NSUIntegerMax - range.location)
        return nil;
    NSString *text = data_->displayed();
    if (range.location > text.length)
        return nil;
    if (range.length > text.length - range.location)
        range.length = text.length - range.location;
    if (!ffi::native_boundary(text, range.location) || !ffi::native_boundary(text, NSMaxRange(range)))
        return nil;
    if (actual)
        *actual = range;
    return [[[NSAttributedString alloc] initWithString:[text substringWithRange:range]] autorelease];
}
- (NSUInteger)characterIndexForPoint:(NSPoint)point {
    return NSNotFound;
}
- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actual {
    if (actual)
        *actual = range;
    if (!data_ || !data_->text_state.enabled)
        return NSZeroRect;
    auto area = data_->text_state;
    return [data_->window convertRectToScreen:[self convertRect:NSMakeRect(area.x, area.y, area.width, area.height)
                                                         toView:nil]];
}
- (void)setMarkedText:(id)value selectedRange:(NSRange)selected replacementRange:(NSRange)replacement {
    if (!data_ || !data_->text_state.enabled || data_->cancelling_text || !data_->is_active())
        return;
    NSString *text = [value isKindOfClass:[NSAttributedString class]] ? [value string] : value;
    NSData *encoded = [text dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
    uint32_t first {}, last {};
    if (!encoded || encoded.length > UINT32_MAX || !ffi::byte_offset(text, selected.location, first) ||
        selected.length > NSUIntegerMax - selected.location || !ffi::byte_offset(text, NSMaxRange(selected), last))
        return;
    ffi::MacosTextTransaction transaction;
    if (!data_->replacement(transaction, replacement))
        return;
    transaction.has_preedit = true;
    transaction.preedit = ffi::bytes(encoded);
    transaction.has_cursor = true;
    transaction.anchor = first;
    transaction.cursor = last;
    transaction.cursor_range = selected.length != 0;
    auto origin = marked_.length ? marked_origin_ : data_->selected().location;
    if (!marked_.length && replacement.location != NSNotFound)
        origin = replacement.location;
    [marked_ release];
    marked_ = [text copy];
    marked_selection_ = selected;
    marked_origin_ = origin == NSNotFound ? 0 : origin;
    data_->publish(transaction);
}
- (void)unmarkText {
    if (!data_)
        return;
    if (!data_->cancelling_text && marked_.length && data_->text_state.enabled) {
        NSData *encoded = [marked_ dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
        if (encoded && encoded.length <= UINT32_MAX) {
            ffi::MacosTextTransaction transaction;
            transaction.has_commit = true;
            transaction.commit = ffi::bytes(encoded);
            transaction.has_preedit = true;
            data_->publish(transaction);
        }
    }
    data_->clear_marked();
}
- (void)insertText:(id)value replacementRange:(NSRange)replacement {
    if (!data_ || !data_->text_state.enabled || data_->cancelling_text || !data_->is_active())
        return;
    NSString *text = [value isKindOfClass:[NSAttributedString class]] ? [value string] : value;
    if (text.length == 1 && [text characterAtIndex:0] >= 0xf700 && [text characterAtIndex:0] <= 0xf7ff)
        return;
    NSData *encoded = [text dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
    if (!encoded || encoded.length > UINT32_MAX)
        return;
    ffi::MacosTextTransaction transaction;
    if (!data_->replacement(transaction, replacement))
        return;
    transaction.has_commit = true;
    transaction.commit = ffi::bytes(encoded);
    transaction.has_preedit = true;
    data_->publish(transaction);
    data_->clear_marked();
}
- (void)doCommandBySelector:(SEL)selector {
    if (selector == @selector(cancelOperation:) && data_)
        data_->cancel_text();
}
@end
