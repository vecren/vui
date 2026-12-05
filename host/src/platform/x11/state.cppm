module vui.host:platform.x11.state;
import :platform.x11.ffi.xcb;
import vui.render;

namespace vui::host::detail {
using namespace rstd::prelude;

class X11State {
    friend struct X11StateTest;
    struct AtomFlags {
        bool fullscreen {}, maximized {}, move_resize {};
        auto operator==(const AtomFlags &) const -> bool = default;
    };
    template <class T>
    struct Query {
        unsigned sequence {};
        bool active {}, dirty { true }, ready {};
        Option<T> value;
    };
    Option<ffi::XcbDispatch> xcb_;
    ffi::xcb_connection_t *connection_ {};
    ffi::xcb_generic_event_t *deferred_ {};
    ffi::xcb_window_t root_ {}, window_ {};
    ffi::xcb_atom_t supported_ {}, state_ {}, fullscreen_ {}, wm_state_ {};
    ffi::xcb_atom_t maximized_horizontal_ {}, maximized_vertical_ {}, move_resize_ {};
    Query<AtomFlags> supported_query_, state_query_;
    Query<bool> minimized_query_;
    Option<AtomFlags> supported_flags_, state_flags_;
    Option<bool> minimized_;
    bool changed_ {}, failed_ {};

    void query(Query<AtomFlags> &query, ffi::xcb_window_t window, ffi::xcb_atom_t property);
    void receive(Query<AtomFlags> &query, bool supported);
    void query_minimized();
    void receive_minimized();
    template <class T>
    void finish(Query<T> &query, Option<T> &destination);
    void event(const ffi::xcb_generic_event_t &event);
    void drain_events(unsigned &count);

  public:
    X11State() = default;
    X11State(const X11State &) = delete;
    auto operator=(const X11State &) -> X11State & = delete;
    ~X11State() { close(); }
    auto open(const char *display, ffi::xcb_window_t root, ffi::xcb_window_t window, ffi::xcb_atom_t supported,
              ffi::xcb_atom_t state, ffi::xcb_atom_t fullscreen, ffi::xcb_atom_t wm_state,
              ffi::xcb_atom_t maximized_horizontal = 0, ffi::xcb_atom_t maximized_vertical = 0,
              ffi::xcb_atom_t move_resize = 0) -> bool;
    void dispatch();
    auto supported() const -> Option<bool> {
        return supported_flags_ ? Some(bool(supported_flags_->fullscreen)) : None<bool>();
    }
    auto active() const -> Option<bool> { return state_flags_ ? Some(bool(state_flags_->fullscreen)) : None<bool>(); }
    auto maximize_supported() const -> Option<bool> {
        return supported_flags_ ? Some(bool(supported_flags_->maximized)) : None<bool>();
    }
    auto maximized() const -> Option<bool> { return state_flags_ ? Some(bool(state_flags_->maximized)) : None<bool>(); }
    auto supports_move_resize() const -> bool { return supported_flags_ && supported_flags_->move_resize; }
    auto minimized() const -> Option<bool> { return minimized_; }
    auto fd() const -> int { return connection_ ? xcb_->xcb_get_file_descriptor(connection_) : -1; }
    auto pending() const -> bool { return deferred_ != nullptr; }
    auto failed() const -> bool { return failed_; }
    auto take_changed() -> bool { return rstd::exchange(changed_, false); }
    void close();
};
}
