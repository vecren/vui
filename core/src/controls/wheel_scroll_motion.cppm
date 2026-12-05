export module vui.controls:wheel_scroll_motion;
import :scroll_types;
import vui;

namespace vui::detail {
class WheelScrollMotion {
    ScrollWheelAnimation curve_;
    Point target_;
    Point start_, velocity_ {};
    Point tangent_x_ {}, tangent_y_ {};
    Serial started_ {}, duration_ {};
    rstd::Option<Serial> last_event_;
    Serial intervals_[2] { 100'000'000, 100'000'000 };
    Scalar stiffness_ { 1250 };

    auto update_timing(Serial time) -> Serial;
    void reset_segment(Serial time, Point target, Point position, Point velocity, Serial duration);

  public:
    struct Sample {
        Point offset, velocity;
        bool finished {};
        rstd::Option<Serial> remaining_ns;
    };

    WheelScrollMotion(ScrollWheelAnimation curve, Point position) : curve_(curve), target_(position), start_(position) {}
    auto target() const -> Point { return target_; }
    void retarget(Serial time, Point target);
    void constrain_target(Serial time, Point target);
    auto sample(Serial time) const -> Sample;
    void shift(Point delta);
};
}
