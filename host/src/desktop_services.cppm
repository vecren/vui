export module vui.host:desktop_services;
export import :desktop_runtime;
import :desktop;
import vui;
import rstd;
using namespace rstd::prelude;
using rstd::rc::Rc;
using rstd::rc::Weak;
using rstd::rc::make_rc;

export namespace vui::host {
class Window;
struct DesktopAccount {
    String id, name, image;
};
namespace detail {
struct DesktopStream {
    Option<DesktopResult> terminal;
    DesktopPromise<empty> done;
    DesktopPromise<Option<LocationFix>> reader;
    Option<LocationFix> last;
    void finish(DesktopResult result);
};
}

class DesktopSession {
    Rc<detail::DesktopStream> stream_;
    DesktopLease lifetime_;

  public:
    DesktopSession(Rc<detail::DesktopStream> state, DesktopLease lifetime)
        : stream_(rstd::move(state)), lifetime_(rstd::move(lifetime)) {}
    auto active() const -> bool { return stream_ && !stream_->terminal; }
    void close() { lifetime_.close(); }
    auto finished() -> DesktopRequest<empty>;

  protected:
    auto stream() -> detail::DesktopStream & { return *stream_.get(); }
};
class LocationSession : public DesktopSession {
  public:
    using DesktopSession::DesktopSession;
    auto next() -> DesktopRequest<Option<LocationFix>>;
};
#if defined(__linux__) && !defined(__ANDROID__)
struct ScreenCastSession {
    DesktopSession session;
    Vec<ScreenCastStream> streams;
    rstd::sync::Arc<rstd::os::fd::OwnedFd> remote;
};
#endif
namespace detail {
struct DesktopRoute {
    Serial id;
    bool cancelled {};
    Box<dyn<rstd::FnMut<void(DesktopEvent)>>> receive;
    Box<dyn<rstd::FnMut<void(DesktopError, bool)>>> fail;
};
struct DesktopListener {
    enum class Kind { Appearance,
                      Drop };
    Kind kind;
    bool active { true };
    Box<dyn<rstd::FnMut<void(const DesktopEvent &)>>> receive;
};
struct DesktopState {
    Rc<DesktopShell> shell;
    Window *window {};
    Serial next { ~Serial {} };
    Vec<Rc<DesktopRoute>> routes;
    Vec<Rc<DesktopListener>> listeners;
    Option<DesktopAppearance> appearance;
    bool watching {}, dropping {};
    void cancel(Serial id);
    void unsubscribe(DesktopListener *listener);
    auto dispatch(DesktopEvent &event) -> bool;
    void close();
};
}

class Desktop {
    friend class Window;
    Rc<detail::DesktopState> state_;
    explicit Desktop(Rc<detail::DesktopState> state) : state_(rstd::move(state)) {}
    auto listen(detail::DesktopListener listener) const -> DesktopOutcome<DesktopLease>;
    auto operation(DesktopAction action) const -> DesktopRequest<empty>;

  public:
    Desktop() = default;
    auto operator==(const Desktop &other) const -> bool { return state_.get() == other.state_.get(); }
    auto available() const -> bool { return state_ && state_->window; }
    auto capabilities() const -> DesktopCapabilities;
    auto choose_files(FileChooserOptions options) const -> DesktopRequest<Vec<String>>;
    auto open_uri(OpenUriOptions options) const -> DesktopRequest<empty>;
    auto open_file(rstd::path::PathBuf path) const -> DesktopRequest<empty>;
    auto open_folder(rstd::path::PathBuf path) const -> DesktopRequest<empty>;
    auto reveal_item(rstd::path::PathBuf path) const -> DesktopRequest<empty>;
    auto menu(Point point, NativeMenu menu) const -> DesktopRequest<Serial>;
    auto account(String reason) const -> DesktopRequest<DesktopAccount>;
    auto screenshot(bool interactive = false) const -> DesktopRequest<String>;
    auto print_pdf(String title, Vec<u8> data) const -> DesktopRequest<empty>;
    auto print_file(String title, rstd::path::PathBuf path) const -> DesktopRequest<empty>;
    auto request_access(DesktopDevice device) const -> DesktopRequest<empty>;
    auto inhibit(unsigned flags, String reason) const -> DesktopRequest<DesktopSession>;
    auto location(LocationOptions options = {}) const -> DesktopRequest<LocationSession>;
#if defined(__linux__) && !defined(__ANDROID__)
    auto screen_cast(ScreenCastOptions options = {}) const -> DesktopRequest<ScreenCastSession>;
    auto install_launcher(String name, Vec<u8> icon, String id, String entry, String target) const -> DesktopRequest<empty>;
    auto uninstall_launcher(String id) const -> DesktopRequest<empty>;
#endif
    template <class F>
    auto watch_appearance(F callback) const -> DesktopOutcome<DesktopLease> {
        return listen({ detail::DesktopListener::Kind::Appearance, true, Box<dyn<rstd::FnMut<void(const DesktopEvent &)>>>::make([callback = rstd::move(callback)](const DesktopEvent &event) mutable {
                            callback(event.as_Appearance().result);
                        }) });
    }
    template <class F>
    auto file_drops(F callback) const -> DesktopOutcome<DesktopLease> {
        return listen({ detail::DesktopListener::Kind::Drop, true, Box<dyn<rstd::FnMut<void(const DesktopEvent &)>>>::make([callback = rstd::move(callback)](const DesktopEvent &event) mutable {
                            const auto &drop = event.as_FileDrop();
                            callback(drop.position, drop.uris);
                        }) });
    }
};
}
