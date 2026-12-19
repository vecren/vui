module vui.host:platform.wayland.presentation;
import :platform.wayland.ffi;
import vui.render;
import rstd;

namespace vui::host::detail {
using namespace rstd::prelude;

class WaylandPresentation {
    using Feedback = ffi::PresentationFeedback;
    using Uint = rstd::uint32_t;
    struct Entry {
        Feedback *proxy {};
        gpu::PresentationSample sample;
    };
    struct State {
        ffi::wp_presentation *manager {};
        Uint name {};
        bool monotonic {}, committing {};
        Vec<Entry> entries;
    };
    // The renderer requests feedback, while the UI thread dispatches the default queue.
    rstd::sync::Mutex<State> state_;

    static void clock_id(void *data, ffi::wp_presentation *, Uint id) {
        static_cast<WaylandPresentation *>(data)->state_.lock().unwrap()->monotonic = id == ffi::monotonic_clock;
    }
    static void sync_output(void *, Feedback *, ffi::wl_output *) {}
    static void presented(void *data, Feedback *proxy, Uint hi, Uint lo, Uint ns, Uint, Uint, Uint, Uint) {
        constexpr Serial billion = 1'000'000'000;
        const auto seconds = (Serial(hi) << 32) | lo;
        Option<Serial> timestamp;
        if (ns < billion && seconds <= (~Serial {} - ns) / billion)
            timestamp = Some(Serial(seconds * billion + ns));
        static_cast<WaylandPresentation *>(data)->complete(proxy, true, timestamp);
    }
    static void discarded(void *data, Feedback *proxy) {
        static_cast<WaylandPresentation *>(data)->complete(proxy, false, None());
    }
    ffi::wp_presentation_listener manager_listener_ { clock_id };
    ffi::wp_presentation_feedback_listener listener_ { sync_output, presented, discarded };

    void complete(Feedback *proxy, bool presented, Option<Serial> timestamp) {
        auto state = state_.lock().unwrap();
        for (auto &entry : state->entries) {
            if (entry.proxy != proxy)
                continue;
            ffi::destroy(rstd::exchange(entry.proxy, nullptr));
            entry.sample.presented = presented;
            if (state->monotonic)
                entry.sample.presented_ns = timestamp;
            return;
        }
    }
    static void release(Entry entry) {
        if (entry.proxy)
            ffi::destroy(entry.proxy);
    }

  public:
    ~WaylandPresentation() {
        auto state = state_.lock().unwrap();
        for (auto &entry : state->entries)
            release(entry);
        if (state->manager)
            ffi::destroy_manager(state->manager);
    }
    void bind(ffi::wl_registry *registry, Uint name) {
        auto state = state_.lock().unwrap();
        if (state->manager)
            return;
        auto manager = static_cast<ffi::wp_presentation *>(
            ffi::wl_registry_bind(registry, name, &ffi::wp_presentation_interface, 1));
        if (!manager)
            return;
        if (ffi::add_listener(manager, &manager_listener_, this)) {
            ffi::destroy_manager(manager);
            return;
        }
        state->manager = manager;
        state->name = name;
    }
    void remove(Uint name) {
        auto state = state_.lock().unwrap();
        if (state->manager && state->name == name)
            ffi::destroy_manager(rstd::exchange(state->manager, nullptr));
    }
    auto request(ffi::wl_surface *surface, FrameIdentity frame) -> bool {
        auto state = state_.lock().unwrap();
        if (!state->manager || !state->monotonic || state->committing)
            return false;
        auto proxy = ffi::presentation_feedback(state->manager, surface);
        if (!proxy)
            return false;
        if (ffi::add_listener(proxy, &listener_, this)) {
            ffi::destroy(proxy);
            return false;
        }
        // Hidden surfaces can withhold feedback indefinitely.
        if (state->entries.len() == usize(32))
            release(state->entries.remove(usize(0)));
        state->entries.push({ proxy, { frame } });
        state->committing = true;
        return true;
    }
    auto committing() -> bool { return state_.lock().unwrap()->committing; }
    void finish(bool accepted) {
        auto state = state_.lock().unwrap();
        if (rstd::exchange(state->committing, false) && !accepted)
            release(state->entries.pop().unwrap());
    }
    auto poll() -> Vec<gpu::PresentationSample> {
        Vec<gpu::PresentationSample> samples;
        auto state = state_.lock().unwrap();
        if (!state->committing)
            state->entries.retain([&](const Entry &entry) {
                if (entry.proxy)
                    return true;
                samples.push(gpu::PresentationSample(entry.sample));
                return false;
            });
        return samples;
    }
};
} // namespace vui::host::detail
