module vui.controls;
import :wheel_scroll_motion;

namespace vui::detail {
namespace {
constexpr Serial min_duration = 50'000'000;
constexpr Serial max_duration = 200'000'000;
constexpr Scalar velocity_weight = .25;
constexpr Scalar stop_control = .6;
constexpr Scalar spring_tolerance = 1.0 / 60;

auto bezier_tangent(Scalar distance, Scalar velocity, Serial duration) -> Point {
    if (distance == 0)
        return {};
    const auto slope = velocity * (Scalar(duration) / 1e9) / distance;
    const auto length = __builtin_hypot(1., slope);
    const auto normalized_slope = finite(slope) ? slope / length : __builtin_copysign(1., slope);
    return {velocity_weight / length, velocity_weight * normalized_slope};
}

auto bezier_position(Scalar t, Scalar control1, Scalar control2) -> Scalar {
    const auto u = 1 - t;
    return 3 * u * t * (u * control1 + t * control2) + t * t * t;
}

auto bezier_derivative(Scalar t, Scalar control1, Scalar control2) -> Scalar {
    const auto u = 1 - t;
    return 3 * (u * u * control1 + 2 * u * t * (control2 - control1) + t * t * (1 - control2));
}

auto bezier_sample(Scalar start, Scalar target, Point tangent, Scalar progress, Scalar seconds) -> ScalarMotion {
    if (start == target)
        return {target, 0};
    Scalar low{}, high{1};
    for (unsigned i{}; i < 32; ++i) {
        const auto t = (low + high) / 2;
        if (bezier_position(t, tangent.x, stop_control) < progress)
            low = t;
        else
            high = t;
    }
    const auto t = (low + high) / 2;
    const auto distance = target - start;
    const auto derivative = bezier_derivative(t, tangent.y, 1) / bezier_derivative(t, tangent.x, stop_control);
    return {start + distance * bezier_position(t, tangent.y, 1), distance / seconds * derivative};
}

auto limited_velocity(Scalar velocity, Scalar distance, Scalar rate) -> Scalar {
    const auto limit = __builtin_fabs(distance) * rate;
    return rstd::cmp::min(limit, rstd::cmp::max(-limit, velocity));
}

auto settled(ScalarMotion value, Scalar target) -> bool {
    return __builtin_fabs(target - value.value) < spring_tolerance &&
           __builtin_fabs(value.velocity) <= 2 * spring_tolerance;
}
}

auto WheelScrollMotion::update_timing(Serial time) -> Serial {
    const auto previous_event = last_event_;
    const auto interval = previous_event ? time - *previous_event : intervals_[0];
    const auto previous_interval = intervals_[0];
    last_event_ = rstd::Some(time);
    if (curve_ == ScrollWheelAnimation::MassSpringDamper) {
        if (!previous_event || interval >= 120'000'000)
            stiffness_ = 1250;
        else if (previous_interval && interval >= 12'000'000 && Scalar(interval) >= 1.3 * Scalar(previous_interval))
            stiffness_ = 2000;
        else
            stiffness_ = 1000;
        intervals_[0] = previous_event ? interval : 0;
        return 0;
    }

    const auto bounded_interval = rstd::cmp::min(interval, 3 * max_duration / 2);
    const auto mean_ms = (bounded_interval + intervals_[0] + intervals_[1]) / 3'000'000;
    intervals_[1] = intervals_[0];
    intervals_[0] = bounded_interval;
    return rstd::cmp::min(max_duration, rstd::cmp::max(min_duration, mean_ms * 2'000'000));
}

void WheelScrollMotion::retarget(Serial time, Point target) {
    time = rstd::cmp::max(time, started_);
    if (last_event_ && time < *last_event_)
        time = *last_event_;
    const auto current = sample(time);
    const auto duration = update_timing(time);
    if (curve_ == ScrollWheelAnimation::Bezier && target == target_ && !current.finished &&
        duration > duration_ - (time - started_))
        return;
    reset_segment(time, target, current.offset, current.velocity, duration);
}

void WheelScrollMotion::constrain_target(Serial time, Point target) {
    if (target == target_)
        return;
    time = rstd::cmp::max(time, started_);
    const auto current = sample(time);
    if (current.finished) {
        reset_segment(time, target, target, {}, 0);
        return;
    }
    const auto remaining = current.remaining_ns ? *current.remaining_ns : 0;
    reset_segment(time, target, current.offset, current.velocity, remaining);
}

void WheelScrollMotion::reset_segment(Serial time, Point target, Point position, Point velocity, Serial duration) {
    start_ = position;
    target_ = target;
    velocity_ = velocity;
    started_ = time;
    duration_ = duration;
    const Point distance{target_.x - start_.x, target_.y - start_.y};
    if (curve_ == ScrollWheelAnimation::MassSpringDamper) {
        const auto rate = __builtin_sqrt(stiffness_);
        velocity_ = {limited_velocity(velocity_.x, distance.x, rate), limited_velocity(velocity_.y, distance.y, rate)};
    } else {
        if (distance.x == 0)
            velocity_.x = 0;
        if (distance.y == 0)
            velocity_.y = 0;
        tangent_x_ = bezier_tangent(distance.x, velocity_.x, duration_);
        tangent_y_ = bezier_tangent(distance.y, velocity_.y, duration_);
    }
}

auto WheelScrollMotion::sample(Serial time) const -> Sample {
    if (!last_event_ || start_ == target_ || curve_ == ScrollWheelAnimation::Immediate)
        return {target_, {}, true};
    const auto elapsed = time > started_ ? time - started_ : 0;
    if (!elapsed)
        return {start_, velocity_, false,
                curve_ == ScrollWheelAnimation::Bezier ? rstd::Some(Serial(duration_)) : rstd::None<Serial>()};
    if (curve_ == ScrollWheelAnimation::MassSpringDamper) {
        const auto damping = 2 * __builtin_sqrt(stiffness_);
        const auto x = Spring{{start_.x, velocity_.x}, target_.x, stiffness_, damping}.sample(elapsed);
        const auto y = Spring{{start_.y, velocity_.y}, target_.y, stiffness_, damping}.sample(elapsed);
        if (settled(x, target_.x) && settled(y, target_.y))
            return {target_, {}, true};
        return {{x.value, y.value}, {x.velocity, y.velocity}, false};
    }
    if (elapsed >= duration_)
        return {target_, {}, true};

    const auto progress = Scalar(elapsed) / Scalar(duration_);
    const auto seconds = Scalar(duration_) / 1e9;
    const auto x = bezier_sample(start_.x, target_.x, tangent_x_, progress, seconds);
    const auto y = bezier_sample(start_.y, target_.y, tangent_y_, progress, seconds);
    return {{x.value, y.value}, {x.velocity, y.velocity}, false, rstd::Some(duration_ - elapsed)};
}

void WheelScrollMotion::shift(Point delta) {
    start_ = {start_.x + delta.x, start_.y + delta.y};
    target_ = {target_.x + delta.x, target_.y + delta.y};
}
}
