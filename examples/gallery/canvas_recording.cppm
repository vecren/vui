export module vui.examples.gallery:canvas_recording;
import vui;
import rstd;

namespace examples::gallery::detail {
struct CanvasPlayback {
    rstd::Option<vui::Serial> previous;

    void pause() { previous = rstd::None(); }

    auto advance(vui::FrameTiming timing) -> vui::Serial {
        auto time = timing.sample_time_ns();
        const auto delta = previous && time > *previous ? time - *previous : 0;
        previous = rstd::Some(time);
        return delta;
    }
};

auto paint_canvas_frame(vui::MotionContext &clock, vui::UiId node, bool running = true)
    -> rstd::Result<vui::MotionStatus, vui::MotionError> {
    if (auto painted = clock.invalidate_paint(node); painted.is_err())
        return rstd::Err(painted.unwrap_err());
    if (!running) return rstd::Ok(vui::MotionStatus::Idle);
    if (auto scheduled = clock.request_frame(); scheduled.is_err())
        return rstd::Err(scheduled.unwrap_err());
    return rstd::Ok(vui::MotionStatus::Running);
}

constexpr vui::Serial canvas_warmup = 8;

struct CanvasRecording {
    vui::Serial frames{};
    vui::CpuTiming paint;

    auto measure() -> vui::CpuTimer {
        return vui::CpuTimer(++frames > canvas_warmup ? &paint : nullptr);
    }
};
} // namespace examples::gallery::detail
