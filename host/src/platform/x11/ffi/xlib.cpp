module;
#include <stdio.h>
module vui.host;
import :platform.x11.ffi.xlib;

namespace ffi {
using namespace rstd::prelude;

auto XlibDispatch::open() -> Option<XlibDispatch> {
    auto opened = rstd::dlopn::Library::open(rstd::ffi::CStr::from_ptr("libX11.so.6"));
    if (opened.is_err())
        return None();
    auto result = XlibDispatch(rstd::move(opened).unwrap());
#define LOAD(name)                                                                                     \
    {                                                                                                  \
        auto symbol = result.library_.symbol<decltype(result.name)>(rstd::ffi::CStr::from_ptr(#name)); \
        if (symbol.is_err())                                                                           \
            return None();                                                                             \
        result.name = rstd::move(symbol).unwrap();                                                     \
        if (!result.name)                                                                              \
            return None();                                                                             \
    }
    LOAD(XCloseDisplay);
    LOAD(XSetClassHint);
    LOAD(XSetWMNormalHints);
    LOAD(XGetWMNormalHints);
    LOAD(XTranslateCoordinates);
    LOAD(XConnectionNumber);
    LOAD(XAddConnectionWatch);
    LOAD(XRemoveConnectionWatch);
    LOAD(XProcessInternalConnection);
    LOAD(XInternalConnectionNumbers);
    LOAD(XCreateSimpleWindow);
    LOAD(XCreateWindow);
    LOAD(XDefaultVisual);
    LOAD(XDefaultDepth);
    LOAD(XDefaultGC);
    LOAD(XDisplayWidth);
    LOAD(XDisplayHeight);
    LOAD(XMapRaised);
    LOAD(XSetTransientForHint);
    LOAD(XGrabKeyboard);
    LOAD(XUngrabKeyboard);
    LOAD(XCreateImage);
    LOAD(XPutImage);
    LOAD(XCreateColormap);
    LOAD(XFreeColormap);
    LOAD(XGetVisualInfo);
    LOAD(XDefaultScreen);
    LOAD(XDestroyWindow);
    LOAD(XGetEventData);
    LOAD(XFreeEventData);
    LOAD(XQueryExtension);
    LOAD(XConvertSelection);
    LOAD(XGetSelectionOwner);
    LOAD(XSetSelectionOwner);
    LOAD(XGetWindowProperty);
    LOAD(XDeleteProperty);
    LOAD(XChangeProperty);
    LOAD(XFreeFontSet);
    LOAD(XOpenIM);
    LOAD(XLocaleOfIM);
    LOAD(XCloseIM);
    LOAD(XDestroyIC);
    LOAD(XFree);
    LOAD(XFilterEvent);
    LOAD(XSetICFocus);
    LOAD(XSetInputFocus);
    LOAD(XWarpPointer);
    LOAD(XUnsetICFocus);
    LOAD(Xutf8LookupString);
    LOAD(Xutf8ResetIC);
    LOAD(XSupportsLocale);
    LOAD(XSetLocaleModifiers);
    LOAD(XRegisterIMInstantiateCallback);
    LOAD(XUnregisterIMInstantiateCallback);
    LOAD(XEventsQueued);
    LOAD(XFlush);
    LOAD(XGrabPointer);
    LOAD(XUngrabPointer);
    LOAD(XCreateFontCursor);
    LOAD(XDefineCursor);
    LOAD(XUndefineCursor);
    LOAD(XFreeCursor);
    LOAD(XInternAtom);
    LOAD(XMapWindow);
    LOAD(XIconifyWindow);
    LOAD(XMoveWindow);
    LOAD(XUnmapWindow);
    LOAD(XNextEvent);
    LOAD(XPeekEvent);
    LOAD(XInitThreads);
    LOAD(XOpenDisplay);
    LOAD(XDisplayString);
    LOAD(XPending);
    LOAD(XResizeWindow);
    LOAD(XGetGeometry);
    LOAD(XRootWindow);
    LOAD(XSelectInput);
    LOAD(XSendEvent);
    LOAD(XSetWMProtocols);
    LOAD(XStoreName);
    LOAD(XSync);
    LOAD(XkbLookupKeySym);
    LOAD(XkbSetDetectableAutoRepeat);
    LOAD(XKeysymToKeycode);
    LOAD(XGetIMValues);
    LOAD(XSetIMValues);
    LOAD(XCreateIC);
    LOAD(XVaCreateNestedList);
    LOAD(XCreateFontSet);
    LOAD(XFreeStringList);
    LOAD(XSetICValues);
    LOAD(XGetICValues);
#undef LOAD
    return Some(rstd::move(result));
}

auto XlibAppearance::create_window(const XlibDispatch &api, Display *display, int screen, Window root, unsigned width,
                                   unsigned height, Colormap &colormap) -> Window {
    char selection[32];
    snprintf(selection, sizeof(selection), "_NET_WM_CM_S%d", screen);
    const auto compositor = api.XInternAtom(display, selection, 1);
    if (!compositor || !api.XGetSelectionOwner(display, compositor))
        return 0;

    auto opened = rstd::dlopn::Library::open(rstd::ffi::CStr::from_ptr("libXrender.so.1"));
    if (!opened)
        return 0;
    render_ = Some(rstd::move(opened).unwrap());
    auto query = render_->symbol<RenderQueryExtension>(rstd::ffi::CStr::from_ptr("XRenderQueryExtension"));
    auto format = render_->symbol<RenderFindVisualFormat>(rstd::ffi::CStr::from_ptr("XRenderFindVisualFormat"));
    int event_base {}, error_base {};
    if (!query || !*query || !format || !*format || !(*query)(display, &event_base, &error_base))
        return 0;

    VisualInfo filter {};
    filter.screen = screen;
    filter.depth = 32;
    filter.c_class = true_color;
    int count {};
    auto visuals = api.XGetVisualInfo(display, visual_filter, &filter, &count);
    if (!visuals)
        return 0;
    Window window {};
    for (int i = 0; i < count; ++i) {
        const auto &info = visuals[i];
        const auto picture = (*format)(display, info.visual);
        if (!picture || picture->type != direct_picture || !picture->direct.alphaMask)
            continue;
        colormap = api.XCreateColormap(display, root, info.visual, alloc_none);
        if (!colormap)
            continue;
        WindowAttributes attributes {};
        attributes.colormap = colormap;
        window = api.XCreateWindow(display, root, 0, 0, width, height, 0, info.depth, input_output, info.visual, window_attributes, &attributes);
        if (window)
            break;
        api.XFreeColormap(display, colormap);
        colormap = 0;
    }
    api.XFree(visuals);
    return window;
}

auto XlibAppearance::probe_input_shape(Display *display) -> bool {
    auto opened = rstd::dlopn::Library::open(rstd::ffi::CStr::from_ptr("libXext.so.6"));
    if (!opened)
        return false;
    shape_ = Some(rstd::move(opened).unwrap());
    auto query = shape_->symbol<ShapeQueryVersion>(rstd::ffi::CStr::from_ptr("XShapeQueryVersion"));
    auto rectangles = shape_->symbol<decltype(rectangles_)>(rstd::ffi::CStr::from_ptr("XShapeCombineRectangles"));
    auto mask = shape_->symbol<decltype(mask_)>(rstd::ffi::CStr::from_ptr("XShapeCombineMask"));
    int major {}, minor {};
    if (!query || !*query || !rectangles || !*rectangles || !mask || !*mask ||
        !(*query)(display, &major, &minor) || major < 1 || (major == 1 && minor < 1))
        return false;
    rectangles_ = *rectangles;
    mask_ = *mask;
    return true;
}

void XlibAppearance::set_input_region(Display *display, Window window, short x, short y, unsigned short width,
                                      unsigned short height) const {
    Rectangle rectangle { x, y, width, height };
    rectangles_(display, window, shape_input, 0, 0, &rectangle, 1, shape_set, unsorted);
}

void XlibAppearance::reset_input_region(Display *display, Window window) const {
    mask_(display, window, shape_input, 0, 0, 0, shape_set);
}

void XlibAppearance::close() {
    rectangles_ = nullptr;
    mask_ = nullptr;
    shape_ = None();
    render_ = None();
}

auto XlibDispatch::styles(XIM im, XIMStyles **styles) const -> char * {
    return XGetIMValues(im, XNQueryInputStyle, styles, nullptr);
}
auto XlibDispatch::destroy_callback(XIM im, XIMCallback *callback) const -> char * {
    return XSetIMValues(im, XNDestroyCallback, callback, nullptr);
}
auto XlibDispatch::create_context(XIM im, Window window, XIMCallback *callback) const -> XIC {
    return XCreateIC(im, XNInputStyle, input_style, XNClientWindow, window, XNFocusWindow, window, XNDestroyCallback, callback, nullptr);
}
auto XlibDispatch::create_callback_context(XIM im, Window window, unsigned long style, XIMCallback *destroy,
                                           XIMCallback *start, XIMCallback *done, XIMCallback *draw,
                                           XIMCallback *caret) const -> XIC {
    auto attrs = XVaCreateNestedList(0, XNPreeditStartCallback, start, XNPreeditDoneCallback, done, XNPreeditDrawCallback, draw, XNPreeditCaretCallback, caret, nullptr);
    if (!attrs)
        return static_cast<XIC>(nullptr);
    auto context = XCreateIC(im, XNInputStyle, style, XNClientWindow, window, XNFocusWindow, window, XNDestroyCallback, destroy, XNPreeditAttributes, attrs, nullptr);
    XFree(attrs);
    return context;
}
auto XlibDispatch::create_fontset(Display *display) const -> XFontSet {
    char **missing {};
    int count {};
    char *fallback {};
    auto font = XCreateFontSet(display, "fixed,*", &missing, &count, &fallback);
    if (missing)
        XFreeStringList(missing);
    return font;
}
auto XlibDispatch::create_position_context(XIM im, Window window, unsigned long style, XIMCallback *destroy,
                                           XFontSet font, XPoint *spot) const -> XIC {
    auto attrs = XVaCreateNestedList(0, XNSpotLocation, spot, XNFontSet, font, nullptr);
    if (!attrs)
        return static_cast<XIC>(nullptr);
    auto context = XCreateIC(im, XNInputStyle, style, XNClientWindow, window, XNFocusWindow, window, XNDestroyCallback, destroy, XNPreeditAttributes, attrs, nullptr);
    XFree(attrs);
    return context;
}
auto XlibDispatch::set_spot(XIC context, XPoint *spot) const -> bool {
    auto attrs = XVaCreateNestedList(0, XNSpotLocation, spot, nullptr);
    if (!attrs)
        return false;
    auto error = XSetICValues(context, XNPreeditAttributes, attrs, nullptr);
    XFree(attrs);
    return !error;
}
auto XlibDispatch::get_spot(XIC context, XPoint *spot) const -> bool {
    XPoint *result {};
    auto attrs = XVaCreateNestedList(0, XNSpotLocation, &result, nullptr);
    if (!attrs)
        return false;
    auto error = XGetICValues(context, XNPreeditAttributes, attrs, nullptr);
    XFree(attrs);
    if (error || !result) {
        if (result)
            XFree(result);
        return false;
    }
    *spot = *result;
    XFree(result);
    return true;
}
auto XlibDispatch::filter_events(XIC ic, unsigned long *mask) const -> char * {
    return XGetICValues(ic, XNFilterEvents, mask, nullptr);
}
} // namespace ffi
