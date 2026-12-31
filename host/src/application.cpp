module;
#if defined(__linux__)
#include <locale.h>
#endif
module vui.host;
import :application;
import :session;
import :frames.worker;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::host {
void init_process(int argc, const char *const *argv) {
#if defined(__linux__)
    // Xlib reads the process character locale when it opens an input method.
    setlocale(LC_CTYPE, "");
#endif
    rstd::env::args_init(argc, argv);
}

auto connect_session(Window &window, UiSession &session) -> Result<empty, gpu::Error> {
    if (session.set_frame_waker(window.event_waker()).is_err()) {
        return Err(gpu::Error { gpu::Stage::State });
    }
    session.input().set_context_menu_trigger(window.backend() == WindowBackend::Win32 ? ContextMenuTrigger::Release
                                                                                      : ContextMenuTrigger::Press);
    session.input().set_native_capture(
        [&window](PointerKind kind, bool enabled) {
            return window.capture(kind, enabled);
        });
    if (session.input().set_native_pointer_cursor([&window](Option<PointerCursorState> state) {
                           window.set_pointer_cursor(state);
                       })
            .is_err()) {
        return Err(gpu::Error { gpu::Stage::State });
    }
    if (session.input()
            .set_native_text_input_state(
                [&window](Option<TextInputState> state) {
                    return window.set_text_input(rstd::move(state));
                })
            .is_err()) {
        return Err(gpu::Error { gpu::Stage::State });
    }
    if (session.input().set_clipboard(detail::HostClipboard { window }).is_err())
        return Err(gpu::Error { gpu::Stage::State });
    return Ok(empty {});
}

static auto host_events(Window &window, Result<WindowEvents, gpu::Error> result) -> HostEvents {
    if (result.is_err()) {
        HostEvents events;
        events.error = Some(result.unwrap_err());
        return events;
    }
    auto events = rstd::move(result).unwrap();
    VkExtent2D extent {};
    if (window.configured()) {
        if (events.surface.presentation) {
            const auto pixels = events.surface.presentation->extent;
            extent = { pixels.width, pixels.height };
        } else if (events.surface.pixel_size) {
            const auto pixels = *events.surface.pixel_size;
            extent = { pixels.width, pixels.height };
        } else {
            extent = window.pixel_extent();
        }
    }
    return { rstd::move(events.input), events.surface, extent, events.redraw, events.close_requested, events.dropped_input, {}, events.minimized, events.suspended, events.frame_opportunity, events.renderer_wake, rstd::move(events.desktop), events.application_wake };
}

auto WindowDriver::wait(Index milliseconds) -> HostEvents {
    return host_events(window, window.wait(milliseconds));
}

auto WindowDriver::wait_with_runtime(Index milliseconds, UiSession &session) -> HostEvents {
#if defined(_WIN32)
    return host_events(window, window.wait(milliseconds, &session));
#else
    return wait_with_runtime(milliseconds, session.local_wait());
#endif
}

#if defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
auto WindowDriver::wait_with_runtime(Index milliseconds, const rstd::async::RuntimeTurn &turn) -> HostEvents {
    return host_events(window, window.wait(milliseconds, turn.wait_fd));
}
#endif

struct Application::Execution {
    ThreadedFrames frames;
    SessionRunner<ThreadedFrames> runner;

    Execution(UiSession &session, bool windowed, Option<FrameWaker> waker, gpu::DrawOptions draw, bool diagnostics)
        : frames(session, windowed, rstd::move(waker), draw, diagnostics), runner(session, frames, { diagnostics }) {}

    auto callbacks(auto &hooks, WindowPhase *phase = nullptr) {
        return callback_hooks(
            [this, &hooks](const HostEvents &batch) {
                frames.set_diagnostic_surface(batch.surface);
                return hooks->before_advance(batch);
            },
            [&hooks](const AdvanceResult &result) {
                return hooks->after_advance(result);
            },
            [&hooks](const FrameEvent &event) {
                return hooks->on_frame_event(event);
            },
            [&hooks, phase] {
                if (!hooks->on_close_requested())
                    return false;
                if (phase)
                    *phase = WindowPhase::Closing;
                return true;
            });
    }
};

Application::Application() = default;

Application::~Application() {
    if (execution_)
        (*execution_)->runner.end_observation(nullptr);
    (void)session_.close();
    window_.close_desktop();
    if (execution_.is_some()) {
        (*execution_)->frames.close();
        (*execution_)->frames.join();
    }
    (void)renderer_.shutdown(5'000'000'000);
}

auto Application::observe_impl(detail::RunObserver callbacks) -> Option<ObservationLease> {
    if (!opened_ || running_ || finished_)
        return None();
    return (*execution_)->runner.observe(rstd::move(callbacks));
}

auto OpenError::message() const -> String {
    if (origin == OpenStage::State)
        return "Invalid window configuration or application state"_Str;
    if (origin == OpenStage::Wake)
        return "Cannot create the window event signal"_Str;
    if (origin == OpenStage::Display) {
        if (display == WindowBackend::Wayland)
            return "Cannot connect to Wayland. Check WAYLAND_DISPLAY, XDG_RUNTIME_DIR and desktop session access"_Str;
        if (display == WindowBackend::X11)
            return "Cannot connect to X11. Check DISPLAY and desktop session access"_Str;
        return "Cannot connect to Wayland or X11. Check WAYLAND_DISPLAY, XDG_RUNTIME_DIR, DISPLAY and desktop session access"_Str;
    }
    if (origin == OpenStage::Window) {
        if (display == WindowBackend::Wayland)
            return "Cannot create the Wayland window"_Str;
        if (display == WindowBackend::X11)
            return "Cannot create the X11 window"_Str;
        return "Cannot create the native window"_Str;
    }
    if (origin == OpenStage::Session)
        return "Cannot connect the window to the UI session"_Str;
    return rstd::format("Cannot initialize the renderer: GPU stage={} vk={}", unsigned(stage), int(result));
}

auto Application::open(ApplicationOptions options) -> Result<empty, OpenError> {
    if (opened_ || finished_)
        return Err(OpenError { OpenStage::State });
#if defined(__linux__) && !defined(__ANDROID__)
    if (options.embed_socket)
        return open_embedded(options);
#endif
    window_.set_embed_parent(options.embed_parent);
    auto opened = window_.open(options.title, options.width, options.height, options.backend, options.decoration, options.client_shadow, options.client_corner_radius, options.transparency, options.app_id, options.icon.rasterize ? WindowIcon {} : options.icon, options.presentation_feedback);
    if (opened.is_err())
        return opened;
    const auto display = window_.backend();
    auto initialized = renderer_.initialize(window_, options.validation, options.readback);
    if (initialized.is_err()) {
        (void)renderer_.shutdown(5'000'000'000);
        window_.close();
        return Err(OpenError { OpenStage::Renderer, display, initialized.unwrap_err() });
    }
#if defined(__linux__) && !defined(__ANDROID__)
    if (options.icon.rasterize)
        window_.set_gpu_icon(options.icon, renderer_);
#endif
    return start(options, true);
}

auto Application::open_embedded(const ApplicationOptions &options) -> Result<empty, OpenError> {
#if defined(__linux__) && !defined(__ANDROID__)
    auto opened = window_.open_embedded(options.embed_socket);
    if (opened.is_err())
        return Err(OpenError { OpenStage::Window, WindowBackend::Embedded, opened.unwrap_err() });
    vrento::vulkan::Extension extensions[] { { true, "VK_KHR_external_memory_fd"_str },
                                             { true, "VK_EXT_external_memory_dma_buf"_str },
                                             { false, "VK_EXT_image_drm_format_modifier"_str } };
    vrento::vulkan::DeviceSessionOptions device;
    device.device_extensions = slice<vrento::vulkan::Extension>::from_raw_parts(extensions, usize(3));
    device.validation = options.validation;
    auto created = vrento::vulkan::DeviceSession::create(device, None(), Some(memory_allocator(MemoryKind::VulkanHost)), memory_allocator(MemoryKind::RenderCache));
    if (created.is_err()) {
        window_.close();
        return Err(OpenError { OpenStage::Renderer, WindowBackend::Embedded, rstd::into<gpu::Error>(created.unwrap_err()) });
    }
    auto session = created.unwrap();
    auto output = window_.make_embedded_output(vrento::vulkan::DeviceSession(session));
    if (!output) {
        window_.close();
        return Err(OpenError { OpenStage::Renderer, WindowBackend::Embedded, gpu::Error { gpu::Stage::Surface } });
    }
    auto initialized = renderer_.initialize(rstd::move(session), options.readback);
    if (initialized.is_ok())
        initialized = renderer_.set_output(rstd::move(output));
    if (initialized.is_err()) {
        (void)renderer_.shutdown(5'000'000'000);
        window_.close();
        return Err(OpenError { OpenStage::Renderer, WindowBackend::Embedded, initialized.unwrap_err() });
    }
    return start(options, false);
#else
    (void)options;
    return Err(OpenError { OpenStage::State, WindowBackend::Embedded, gpu::Error { gpu::Stage::Unsupported } });
#endif
}

auto Application::start(const ApplicationOptions &opened, bool windowed) -> Result<empty, OpenError> {
    auto options = opened;
    const auto display = window_.backend();
    auto connected = connect_session(window_, session_);
    if (connected.is_err()) {
        (void)renderer_.shutdown(5'000'000'000);
        window_.close();
        return Err(OpenError { OpenStage::Session, display, connected.unwrap_err() });
    }
    const auto glyph_coverage = rstd::env::var("VUI_GLYPH_COVERAGE"_str);
    if (glyph_coverage) {
        const auto value = glyph_coverage->as_str();
        if (value == "adaptive"_str)
            options.draw.glyph_coverage = gpu::GlyphCoverageMode::LuminanceAdaptive;
        else if (value == "uniform"_str)
            options.draw.glyph_coverage = gpu::GlyphCoverageMode::UniformContrast;
    }
    execution_ = Some(Box<Execution>::make(session_, windowed, window_.make_waker(detail::WindowWake::Renderer), options.draw, options.diagnostics));
    (*execution_)->frames.set_frame_interval(frame_interval_ns_);
    (void)(*execution_)->frames.set_present_mode(presentation_);
    (void)runtime_.attach(window_);
    opened_ = true;
    return Ok(empty {});
}

void Application::set_frame_interval(Serial value) {
    if (frame_interval_ns_ == value)
        return;
    frame_interval_ns_ = value;
    if (execution_.is_some())
        (*execution_)->frames.set_frame_interval(value);
    session_.document().bindings().wake();
}

auto Application::set_image_retention_bytes(Serial bytes) -> Result<empty, gpu::Error> {
    if (!opened_ || finished_)
        return Err(gpu::Error { gpu::Stage::State });
    return (*execution_)->frames.set_image_retention_bytes(bytes);
}

void Application::set_diagnostics_enabled(bool enabled) {
    if (!opened_ || !(*execution_)->frames.set_diagnostics_enabled(enabled))
        return;
    (*execution_)->runner.set_diagnostics({ .timings = enabled });
    request_redraw();
}

auto Application::set_diagnostic_ram_source(Option<DiagnosticRamSource> source) -> Result<empty, gpu::Error> {
    if (!opened_)
        return Err(gpu::Error { gpu::Stage::State });
    if ((*execution_)->frames.set_diagnostic_ram_source(rstd::move(source)))
        request_redraw();
    return Ok(empty {});
}

auto Application::set_present_mode(gpu::PresentMode mode) -> Result<empty, gpu::Error> {
    if (finished_ || unsigned(mode) > unsigned(gpu::PresentMode::FifoRelaxed))
        return Err(gpu::Error { gpu::Stage::State });
    if (presentation_ == mode)
        return Ok(empty {});
    if (execution_.is_some()) {
        auto configured = (*execution_)->frames.set_present_mode(mode);
        if (configured.is_err())
            return configured;
    }
    presentation_ = mode;
    request_redraw();
    return Ok(empty {});
}

void Application::request_close() {
    if (opened_)
        (*execution_)->runner.request_close();
    session_.document().bindings().wake();
}

void Application::request_redraw() {
    if (running_)
        (*execution_)->runner.request_redraw();
    session_.document().bindings().wake();
}

auto Application::request_capture() -> Result<Serial, FrameRequestError> {
    if (execution_.is_none())
        return Err(FrameRequestError::Closing);
    return (*execution_)->frames.request_capture();
}

auto Application::request_capture(CaptureSelection selection) -> Result<Serial, FrameRequestError> {
    if (execution_.is_none())
        return Err(FrameRequestError::Closing);
    auto requested = (*execution_)->frames.request_capture(selection);
    if (requested.is_ok())
        request_redraw();
    return requested;
}

auto Application::snapshot() -> RenderSnapshot {
    return execution_.is_some() ? (*execution_)->frames.snapshot() : RenderSnapshot {};
}

auto Application::start() -> Result<empty, RunError> {
    if (!opened_ || running_ || finished_)
        return Err(RunError { RunStage::State });
    auto &execution = **execution_;
    auto started = execution.frames.start(renderer_, render_thread_init_.take());
    if (started.is_err()) {
        RunError error { RunStage::Frame, {}, Some(started.unwrap_err()) };
        execution.runner.end_observation(&error);
        return Err(rstd::move(error));
    }
    running_ = true;
    return Ok(empty {});
}
void Application::finish() {
    window_.close_desktop();
    running_ = false;
    (*execution_)->frames.join();
    opened_ = false;
    finished_ = true;
}

auto Application::run_with_hooks(mut_ref<dyn<RunHooks>> hooks, mut_ref<WakeCallback> wake,
                                 mut_ref<ErrorCallback> before_error_close) -> Result<RunStats, RunError> {
    if (grouped_)
        return Err(RunError { RunStage::State });
    auto started = start();
    if (!started)
        return Err(started.unwrap_err());
    auto &execution = **execution_;
    auto callbacks = execution.callbacks(hooks);
    WindowDriver driver { window_ };
    auto result = execution.runner.run(
        driver,
        callbacks,
        [&](const HostEvents &events) {
            return (*wake)(events);
        },
        [&](const RunError &error) {
            (*before_error_close)(error);
        });
    finish();
    return result;
}

struct WindowGroup::Entry {
    WindowId id;
    Box<dyn<RunHooks>> hooks;
    Box<Application::WakeCallback> wake;
    Application app;
    WindowPhase phase { WindowPhase::Open };
    Serial deadline_ns {};
    Option<WindowResult> result;

    Entry(WindowId id, Box<dyn<RunHooks>> hooks, Box<Application::WakeCallback> wake)
        : id(id), hooks(rstd::move(hooks)), wake(rstd::move(wake)) {}
};
WindowGroup::WindowGroup() = default;
WindowGroup::~WindowGroup() {
    stopping_ = true;
    auto entries = rstd::exchange(entries_, Vec<Box<Entry>> {});
}

auto WindowGroup::open_impl(ApplicationOptions options, Box<dyn<RunHooks>> hooks, Box<Application::WakeCallback> wake)
    -> Result<WindowId, OpenError> {
    if (stopping_ || !next_id_)
        return Err(OpenError { OpenStage::State });
    WindowId id { next_id_++ };
    auto entry = Box<Entry>::make(id, rstd::move(hooks), rstd::move(wake));
    entry->app.runtime_ = runtime_;
    auto opened = entry->app.open(options);
    if (!opened)
        return Err(opened.unwrap_err());
    entry->app.grouped_ = true;
    entries_.push(rstd::move(entry));
    return Ok(id);
}
auto WindowGroup::lookup(WindowId id) -> Entry * {
    for (auto &entry : entries_)
        if (entry->id == id && !entry->result)
            return &*entry;
    return nullptr;
}
auto WindowGroup::get(WindowId id) -> Application * {
    auto entry = lookup(id);
    return entry ? &entry->app : nullptr;
}
auto WindowGroup::phase(WindowId id) -> Option<WindowPhase> {
    auto entry = lookup(id);
    return entry ? Some(WindowPhase(entry->phase)) : None<WindowPhase>();
}
auto WindowGroup::request_close(WindowId id) -> bool {
    auto entry = lookup(id);
    if (!entry || entry->phase == WindowPhase::Closing)
        return false;
    entry->app.request_close();
    return true;
}
void WindowGroup::request_close_all() {
    for (auto &entry : entries_)
        if (!entry->result && entry->phase != WindowPhase::Closing)
            entry->app.request_close();
}
auto WindowGroup::run_impl(mut_ref<Closed> closed) -> Result<empty, RunError> {
    if (driving_ || stopping_)
        return Err(RunError { RunStage::State });
    driving_ = true;
    Vec<WindowWait> waits;
    Option<RunError> failure;
    while (!entries_.is_empty()) {
        // Callbacks can append entries. They join the next turn, and removals wait until every pump returns.
        const auto count = entries_.len();
        waits.clear();
        Index timeout = ~Index {};
        for (usize i; i < count; ++i) {
            auto &entry = *entries_[i];
            auto &app = entry.app;
            if (entry.phase == WindowPhase::Open) {
                auto started = app.start();
                if (!started) {
                    entry.result = Some(WindowResult(Err(started.unwrap_err())));
                    timeout = 0;
                    continue;
                }
                entry.phase = WindowPhase::Running;
            }
            auto &execution = **app.execution_;
            const auto timing = app.window_.timing();
            const auto delay = execution.runner.next_wait(timing, true);
            entry.deadline_ns = timing.now_ns + Serial(delay) * 1'000'000;
            timeout = rstd::min(timeout, delay);
            waits.push({ &app.window_, &app.session_ });
        }
        if (entries_.len() != count)
            timeout = 0;
        if (timeout && !waits.is_empty()) {
            auto waited = Window::wait_any(waits.as_slice(), timeout);
            if (!waited) {
                failure = Some(RunError { RunStage::Host, {}, Some(waited.unwrap_err()) });
                stopping_ = true;
            }
        }
        for (usize i; i < count; ++i) {
            auto &entry = *entries_[i];
            if (entry.result)
                continue;
            auto &app = entry.app;
            auto &execution = **app.execution_;
            WindowDriver driver { app.window_ };
            auto events = driver.wait_with_runtime(0, app.session_);
            if (failure)
                events.error = failure->gpu.clone();
            auto clock = [&] {
                return driver.timing();
            };
            auto hooks = execution.callbacks(entry.hooks, &entry.phase);
            auto wake = [&](const HostEvents &batch) {
                return (*entry.wake)(batch);
            };
            auto pumped = execution.runner.pump_turn(events, clock, hooks, wake, clock().now_ns >= entry.deadline_ns);
            if (!pumped) {
                auto error = pumped.unwrap_err();
                execution.runner.abort(driver, error, detail::IgnoreRunError {});
                entry.result = Some(WindowResult(Err(rstd::move(error))));
            } else if (!*pumped) {
                entry.result = Some(WindowResult(Ok(execution.runner.stats())));
            }
            if (entry.result)
                app.finish();
        }
        for (usize i; i < entries_.len();) {
            if (!entries_[i]->result) {
                ++i;
                continue;
            }
            WindowId id = entries_[i]->id;
            auto result = entries_[i]->result.take().unwrap();
            (void)entries_.remove(i);
            (*closed)(id, result);
        }
    }
    driving_ = false;
    if (failure)
        return Err(rstd::move(*failure));
    return Ok(empty {});
}
} // namespace vui::host
