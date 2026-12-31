module vui.host:platform.x11.clipboard;
import :platform.x11.ffi.xlib;
import :platform.x11.clipboard_owner;
import :desktop;
import vui.render;

namespace vui::host::detail {
using namespace rstd::prelude;
using namespace rstd::literals;

class X11Clipboard {
    static constexpr Index limit = 1'048'576;
    static constexpr Serial timeout_ns = 5'000'000'000;
    struct Drag {
        rstd::uint32_t source {}, version {};
        bool uri_list {};
        Option<Point> position;
    };
    struct Request {
        Serial id {}, deadline {};
        ffi::Window window {};
        ffi::Atom target {};
        Drag drop;
        rstd::uint32_t timestamp {};
        Option<ClipboardImageFormat> image;
        bool incremental {}, overflow {};
        Vec<u8> bytes;
    };
    const ffi::XlibDispatch *xlib_ {};
    ffi::Display *display_ {};
    ffi::Window root_ {};
    ffi::Atom clipboard_ {}, utf8_ {}, property_ {}, incr_ {}, targets_ {};
    ffi::Atom images_[ClipboardImage::format_count] {};
    Vec<Box<Request>> requests_;
    const X11ClipboardOwner *peer_ {};
    ffi::Window window_ {};
    bool drops_enabled_ {};
    ffi::Atom aware_ {}, enter_ {}, leave_ {}, position_ {}, status_ {}, drop_ {}, finished_ {};
    ffi::Atom type_list_ {}, selection_ {}, copy_ {}, uri_list_ {};
    Drag drag_;
    Vec<DesktopEvent> drops_;
    void finish_drop(const Drag &drag, bool accepted);
    auto start(Serial id, ffi::Atom target, Drag drop, rstd::uint32_t timestamp) -> Result<empty, ClipboardError>;
    void *sink_ {};
    void (*emit_)(void *, InputEvent) {};

    static auto now() -> Serial {
        auto value = rstd::time::Instant::now().duration_since_epoch().as_nanos().to_primitive();
        return value > ~Serial {} ? ~Serial {} : Serial(value);
    }
    void finish(usize index, Option<ClipboardError> error = None());
    void convert(Request &request) {
        xlib_->XConvertSelection(display_, request.drop.source ? selection_ : clipboard_, request.target, property_, request.window, request.timestamp);
        xlib_->XFlush(display_);
    }
    void property(usize index, bool initial);

  public:
    X11Clipboard(void *sink, void (*emit)(void *, InputEvent)) : sink_(sink), emit_(emit) {}
    X11Clipboard(const X11Clipboard &) = delete;
    auto operator=(const X11Clipboard &) -> X11Clipboard & = delete;
    void open(const ffi::XlibDispatch &api, ffi::Display *display, ffi::Window root, ffi::Window window, const X11ClipboardOwner &peer);
    void set_file_drop(bool enabled);
    auto client_message(const ffi::XEvent &event, Rect content) -> bool;
    auto has_file_drops() const -> bool { return !drops_.is_empty(); }
    void take_file_drops(Vec<DesktopEvent> &out) {
        for (auto &event : drops_)
            out.push(rstd::move(event));
        drops_.clear();
    }
    auto request(Serial id, ClipboardRead read = ClipboardRead::Text) -> Result<empty, ClipboardError>;
    auto event(const ffi::XEvent &event) -> bool;
    void expire();
    auto wait(Index milliseconds) const -> Index;
    auto pending() const -> usize { return requests_.len(); }
    void close() {
        if (display_)
            for (const auto &request : requests_) {
                if (request->drop.source)
                    finish_drop(request->drop, false);
                xlib_->XDestroyWindow(display_, request->window);
            }
        drops_enabled_ = false;
        drops_.clear();
        drag_ = {};
        peer_ = nullptr;
        window_ = 0;
        requests_.clear();
        display_ = nullptr;
        root_ = 0;
        xlib_ = nullptr;
    }
};
}
