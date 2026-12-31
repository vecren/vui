export module vui.host:application;
export import :diagnostics;
import :frames;
import :runner;
import :window;
import :desktop_services;
using namespace rstd::prelude;

export namespace vui::host {
// Call from main before starting threads. Embedded hosts retain their own process settings.
[[unsafe]] void init_process(int argc, const char *const *argv);

struct ApplicationOptions {
    const char *title { "vui" };
    Index width { 1280 }, height { 720 };
    bool validation { true }, readback {};
    WindowBackend backend { WindowBackend::Automatic };
    gpu::DrawOptions draw { .timings = true };
    WindowDecoration decoration { WindowDecoration::System };
    ClientShadow client_shadow { ClientShadow::Default };
    Scalar client_corner_radius { default_client_corner_radius };
    WindowTransparency transparency { WindowTransparency::Default };
    const char *app_id {};
    bool diagnostics {};
    WindowIcon icon;
    // Linux: draw for an embedder listening on this Unix socket instead of opening a window.
    // Title, size, decoration and icon are ignored; the embedder configures the surface.
    const char *embed_socket {};
    // Native parent window (an X11 window ID) for embedding into another application.
    Serial embed_parent {};
    bool presentation_feedback {};
};
struct WindowDriver {
    Window &window;
    auto timing() -> FrameTiming { return window.timing(); }
    auto wait(Index milliseconds) -> HostEvents;
    auto wait_with_runtime(Index milliseconds, UiSession &session) -> HostEvents;
#if defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
    auto wait_with_runtime(Index milliseconds, const rstd::async::RuntimeTurn &turn) -> HostEvents;
#endif
};
auto connect_session(Window &window, UiSession &session) -> Result<empty, gpu::Error>;
// UI methods and hooks run on the calling thread; renderer access stays private.
class Application {
    friend class WindowGroup;
    struct Execution;
    DesktopRuntime runtime_;
    Window window_;
    gpu::Renderer renderer_;
    UiSession session_;
    Option<Box<Execution>> execution_;
    Option<RenderThreadInit> render_thread_init_;
    Serial frame_interval_ns_ {};
    gpu::PresentMode presentation_ { gpu::PresentMode::Fifo };
    bool opened_ {}, running_ {}, finished_ {}, grouped_ {};
    using WakeCallback = dyn<rstd::FnMut<Result<bool, UiError>(const HostEvents &)>>;
    using ErrorCallback = dyn<rstd::FnMut<void(const RunError &)>>;
    auto observe_impl(detail::RunObserver callbacks) -> Option<ObservationLease>;
    auto open_embedded(const ApplicationOptions &options) -> Result<empty, OpenError>;
    auto start(const ApplicationOptions &options, bool windowed) -> Result<empty, OpenError>;
    auto start() -> Result<empty, RunError>;
    void finish();
    auto run_with_hooks(mut_ref<dyn<RunHooks>> hooks, mut_ref<WakeCallback> wake, mut_ref<ErrorCallback> before_error_close)
        -> Result<RunStats, RunError>;

  public:
    Application();
    Application(const Application &) = delete;
    ~Application();
    auto desktop_runtime() const -> DesktopRuntime { return runtime_; }
    auto window() -> Window & { return window_; }
    auto session() -> UiSession & { return session_; }
    // Producer contexts obtain a shared device before the renderer thread starts.
    auto device_session() const -> Result<vrento::vulkan::DeviceSession, gpu::Error> {
        if (!opened_ || running_)
            return Err(gpu::Error { gpu::Stage::State });
        return renderer_.device_session();
    }
    // Queues the budget for opted-in idle textures, including during run(). Zero disables retention.
    auto set_image_retention_bytes(Serial bytes) -> Result<empty, gpu::Error>;
    void set_diagnostics_enabled(bool enabled);
    // Takes ownership of the sampler for an open application and invokes it on the UI thread.
    auto set_diagnostic_ram_source(Option<DiagnosticRamSource> source) -> Result<empty, gpu::Error>;
    auto frame_waker() const -> Option<FrameWaker> { return window_.frame_waker(); }
    auto backend() const -> WindowBackend { return window_.backend(); }
    auto resize(Index width, Index height) -> Result<empty, gpu::Error> { return window_.resize(width, height); }
    auto open(ApplicationOptions options = {}) -> Result<empty, OpenError>;
    // The render thread calls this once and drops the callback with its captures on exit.
    auto set_render_thread_init(RenderThreadInit init) -> bool {
        if (!opened_ || running_ || finished_ || render_thread_init_)
            return false;
        render_thread_init_ = Some(rstd::move(init));
        return true;
    }
    // Register between open and run. The last callback receives nullptr on normal close.
    template <class After, class Frame, class End>
    auto observe(After after, Frame frame, End end) -> Option<ObservationLease> {
        return observe_impl({ detail::RunObserver::After::make(rstd::move(after)),
                              detail::RunObserver::Frame::make(rstd::move(frame)),
                              detail::RunObserver::End::make(rstd::move(end)) });
    }
    void request_close();
    void request_redraw();
    void set_frame_interval(Serial value);
    auto set_present_mode(gpu::PresentMode mode) -> Result<empty, gpu::Error>;
    auto request_capture() -> Result<Serial, FrameRequestError>;
    auto request_capture(CaptureSelection selection) -> Result<Serial, FrameRequestError>;
    auto snapshot() -> RenderSnapshot;
    // The optional wake callback drains application work before scheduling. Return true to require an advance.
    // A failed pump notifies the caller synchronously before closing the session and releasing its UI tree.
    template <class Hooks, class Wake = detail::AdvanceOnWake, class BeforeErrorClose = detail::IgnoreRunError>
        requires rstd::Impled<Hooks, RunHooks>
    auto run(Hooks &hooks, Wake &&wake = {}, BeforeErrorClose &&before_error_close = {}) -> Result<RunStats, RunError> {
        return run_with_hooks(dyn<RunHooks>::from_ref(hooks).as_mut_ref(), WakeCallback::from_ref(wake).as_mut_ref(), ErrorCallback::from_ref(before_error_close).as_mut_ref());
    }
};

struct WindowId {
    Serial value {};
    auto operator==(const WindowId &) const -> bool = default;
};
enum class WindowPhase { Open,
                         Running,
                         Closing };
using WindowResult = Result<RunStats, RunError>;

class WindowGroup {
    struct Entry;
    DesktopRuntime runtime_;
    Vec<Box<Entry>> entries_;
    Serial next_id_ { 1 };
    bool driving_ {}, stopping_ {};
    using Closed = dyn<rstd::FnMut<void(WindowId, const WindowResult &)>>;
    auto open_impl(ApplicationOptions, Box<dyn<RunHooks>>, Box<Application::WakeCallback>) -> Result<WindowId, OpenError>;
    auto run_impl(mut_ref<Closed>) -> Result<empty, RunError>;
    auto lookup(WindowId id) -> Entry *;

  public:
    WindowGroup();
    ~WindowGroup();
    auto desktop_runtime() const -> DesktopRuntime { return runtime_; }
    WindowGroup(const WindowGroup &) = delete;
    auto operator=(const WindowGroup &) -> WindowGroup & = delete;
    template <class Hooks, class Wake = detail::AdvanceOnWake>
        requires rstd::Impled<Hooks, RunHooks>
    auto open(ApplicationOptions options, Hooks hooks, Wake wake = {}) -> Result<WindowId, OpenError> {
        return open_impl(options, Box<dyn<RunHooks>>::make(rstd::move(hooks)), Box<Application::WakeCallback>::make(rstd::move(wake)));
    }
    auto get(WindowId id) -> Application *;
    auto phase(WindowId id) -> Option<WindowPhase>;
    auto size() const -> usize { return entries_.len(); }
    auto request_close(WindowId id) -> bool;
    void request_close_all();
    template <class F>
    auto run(F &&closed) -> Result<empty, RunError> {
        return run_impl(Closed::from_ref(closed).as_mut_ref());
    }
};
} // namespace vui::host
