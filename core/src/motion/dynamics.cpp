module vui;
import rstd;
import :motion.dynamics;

namespace vui {
auto SpringSpec::valid() const -> bool {
    return finite(stiffness) && stiffness > 0 && finite(damping_ratio) && damping_ratio >= 0 &&
           finite(2 * damping_ratio * rstd::f64(stiffness).sqrt().to_primitive());
}

auto SpringSpec::make(ScalarMotion initial, Scalar target) const -> Spring {
    return { initial, target, stiffness, 2 * damping_ratio * rstd::f64(stiffness).sqrt().to_primitive() };
}

SpringTransition::SpringTransition(Scalar value, Scalar position_tolerance, Scalar velocity_tolerance) {
    if (finite(position_tolerance) && position_tolerance >= 0)
        position_tolerance_ = position_tolerance;
    if (finite(velocity_tolerance) && velocity_tolerance >= 0)
        velocity_tolerance_ = velocity_tolerance;
    snap(value, 0);
}

auto SpringTransition::settled(ScalarMotion value) const -> bool {
    return spring_.settled(value, position_tolerance_, velocity_tolerance_);
}

auto SpringTransition::sample(Serial now) const -> ScalarMotion {
    const auto value = now <= started_ ? spring_.initial : spring_.sample(now - started_);
    return settled(value) ? ScalarMotion { spring_.target } : value;
}

auto SpringTransition::running(Serial now) const -> bool { return !settled(sample(now)); }

auto SpringTransition::retarget(Scalar target, Serial now, SpringSpec spec) -> bool {
    if (!finite(target) || !spec.valid() || (target == spring_.target && spec == spec_))
        return false;
    const auto start = rstd::cmp::max(now, started_);
    const auto initial = sample(start);
    if (!finite(initial.value - target) || !finite(initial.velocity))
        return false;
    spring_ = spec.make(initial, target);
    spec_ = spec;
    started_ = start;
    return true;
}

void SpringTransition::snap(Scalar value, Serial now) {
    if (!finite(value))
        return;
    spring_.initial = { value, 0 };
    spring_.target = value;
    started_ = rstd::cmp::max(now, started_);
}
} // namespace vui
