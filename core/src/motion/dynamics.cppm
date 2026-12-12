export module vui:motion.dynamics;
import rstd;
import :types;
using namespace rstd::prelude;

export namespace vui {
struct ScalarMotion {
    Scalar value {}, velocity {};
};
struct Spring {
    ScalarMotion initial;
    Scalar target {}, stiffness { 250 }, damping { 30 }, mass { 1 };
    auto valid() const -> bool {
        return finite(initial.value) && finite(initial.velocity) && finite(target) && finite(stiffness) &&
               stiffness > 0 && finite(damping) && damping >= 0 && finite(mass) && mass > 0;
    }
    auto sample(Serial elapsed_ns) const -> ScalarMotion {
        auto t = Scalar(elapsed_ns) / 1'000'000'000;
        auto x = initial.value - target, v = initial.velocity;
        auto a = damping / (2 * mass), w2 = stiffness / mass, discriminant = a * a - w2;
        if (rstd::f64(discriminant).abs().to_primitive() < 1e-9) {
            auto b = v + a * x, decay = rstd::f64(-a * t).exp().to_primitive();
            return { target + decay * (x + b * t), decay * (v - a * b * t) };
        }
        if (discriminant < 0) {
            auto w = rstd::f64(-discriminant).sqrt().to_primitive(), b = (v + a * x) / w;
            const auto decay = rstd::f64(-a * t).exp().to_primitive();
            const auto angle = rstd::f64(w * t);
            const auto c = angle.cos().to_primitive(), s = angle.sin().to_primitive();
            return { target + decay * (x * c + b * s), decay * ((b * w - a * x) * c - (x * w + a * b) * s) };
        }
        auto root = rstd::f64(discriminant).sqrt().to_primitive(), r1 = -a + root, r2 = -a - root;
        auto c1 = (v - r2 * x) / (r1 - r2), c2 = x - c1;
        auto e1 = rstd::f64(r1 * t).exp().to_primitive(), e2 = rstd::f64(r2 * t).exp().to_primitive();
        return { target + c1 * e1 + c2 * e2, r1 * c1 * e1 + r2 * c2 * e2 };
    }
    auto settled(ScalarMotion value, Scalar position_tolerance = .001, Scalar velocity_tolerance = .001) const -> bool {
        return rstd::f64(value.value - target).abs().to_primitive() <= position_tolerance &&
               rstd::f64(value.velocity).abs().to_primitive() <= velocity_tolerance;
    }
};
struct SpringSpec {
    Scalar stiffness { 250 }, damping_ratio { 1 };
    auto valid() const -> bool;
    auto make(ScalarMotion initial, Scalar target) const -> Spring;
    friend auto operator==(const SpringSpec &, const SpringSpec &) -> bool = default;
};
class SpringTransition {
    Spring spring_;
    SpringSpec spec_;
    Serial started_ {};
    Scalar position_tolerance_ { .001 }, velocity_tolerance_ { .001 };

    auto settled(ScalarMotion value) const -> bool;

  public:
    SpringTransition() = default;
    explicit SpringTransition(Scalar value, Scalar position_tolerance = .001, Scalar velocity_tolerance = .001);
    auto target() const -> Scalar { return spring_.target; }
    auto sample(Serial now) const -> ScalarMotion;
    auto running(Serial now) const -> bool;
    // Invalid values leave the transition alone. Earlier timestamps use the current segment's start time.
    auto retarget(Scalar target, Serial now, SpringSpec spec) -> bool;
    void snap(Scalar value, Serial now);
};
struct Decay {
    ScalarMotion initial;
    Scalar drag { 8 };
    auto valid() const -> bool { return finite(initial.value) && finite(initial.velocity) && finite(drag) && drag > 0; }
    auto sample(Serial elapsed_ns) const -> ScalarMotion {
        auto decay = rstd::f64(-drag * Scalar(elapsed_ns) / 1'000'000'000).exp().to_primitive();
        return { initial.value + initial.velocity * (1 - decay) / drag, initial.velocity * decay };
    }
};
} // namespace vui
