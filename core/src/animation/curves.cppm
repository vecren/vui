export module vui:animation.curves;
import rstd;
import :types;
using namespace rstd::prelude;
export namespace vui {
struct CubicBezierSample {
    Scalar value {}, derivative {};
};
struct CubicBezier {
    Scalar x1 {}, y1 {}, x2 { 1 }, y2 { 1 };
    auto valid() const -> bool;
    // A valid curve leaves progress outside [0, 1] unchanged.
    auto sample(Scalar progress) const -> Scalar;
    // The slope is dy/dx, one-sided at the endpoints and potentially infinite at vertical tangents.
    auto sample_with_derivative(Scalar progress) const -> CubicBezierSample;
    friend auto operator==(const CubicBezier &, const CubicBezier &) -> bool = default;
};
struct CubicBezierSegment {
    Point start, control1, control2, end;
};
struct CubicBezierPath {
    // Segments share endpoints from (0, 0) to (1, 1), with x increasing across each segment.
    slice<CubicBezierSegment> segments;
    auto valid() const -> bool;
    // A valid path leaves progress outside [0, 1] unchanged.
    auto sample(Scalar progress) const -> Scalar;
};
enum class ScalarCurveArithmetic { Double,
                                   Float32Horner };
struct ScalarCurveKey {
    Scalar time, a, b, c, d;

  private:
    friend struct ScalarCurve;
    static auto rounded(Scalar value) -> Scalar {
        // A stored float prevents contraction across separate rounding points.
        volatile float result = float(value);
        return Scalar(result);
    }

  public:
    auto sample(Scalar delta, ScalarCurveArithmetic arithmetic = ScalarCurveArithmetic::Double) const -> Scalar {
        if (unsigned(arithmetic) > unsigned(ScalarCurveArithmetic::Float32Horner))
            return rstd::f64::NAN_.to_primitive();
        if (arithmetic == ScalarCurveArithmetic::Double)
            return ((a * delta + b) * delta + c) * delta + d;
        delta = rounded(delta);
        auto value = rounded(a * delta);
        value = rounded(value + b);
        value = rounded(value * delta);
        value = rounded(value + c);
        value = rounded(value * delta);
        return rounded(value + d);
    }
};
struct ScalarCurveRange {
    Scalar minimum {}, maximum {};
};
struct ScalarCurve {
    Scalar start {}, stop {}, speed { 1 };
    slice<ScalarCurveKey> keys;

  private:
    static auto polynomial(ScalarCurveKey key, Scalar delta) -> Scalar { return key.sample(delta); }
    static auto rounded(Scalar value) -> Scalar { return ScalarCurveKey::rounded(value); }
    template <class F>
    void segments(Scalar begin, Scalar end, F &&visit) const {
        if (keys.is_empty())
            return;
        auto key = keys[usize()];
        usize next(1);
        while (next < keys.len() && keys[next].time <= begin)
            key = keys[next++];
        while (begin < end) {
            auto stop = next < keys.len() ? rstd::f64(end).min(rstd::f64(keys[next].time)).to_primitive() : end;
            visit(key, begin - key.time, stop - key.time);
            begin = stop;
            if (next < keys.len())
                key = keys[next++];
        }
    }

  public:
    auto valid(ScalarCurveArithmetic arithmetic = ScalarCurveArithmetic::Double) const -> bool {
        if (unsigned(arithmetic) > unsigned(ScalarCurveArithmetic::Float32Horner) || !finite(start) || !finite(stop) ||
            stop < start || !finite(speed) || speed <= 0)
            return false;
        Option<Scalar> previous;
        for (auto key : keys) {
            if (!finite(key.time) || !finite(key.a) || !finite(key.b) || !finite(key.c) || !finite(key.d) ||
                (previous.is_some() && key.time <= *previous))
                return false;
            if (arithmetic == ScalarCurveArithmetic::Float32Horner &&
                (rounded(key.time) != key.time || rounded(key.a) != key.a || rounded(key.b) != key.b ||
                 rounded(key.c) != key.c || rounded(key.d) != key.d))
                return false;
            previous = Some(key.time);
        }
        return true;
    }
    auto sample(Scalar elapsed, ScalarCurveArithmetic arithmetic = ScalarCurveArithmetic::Double) const -> Scalar {
        if (unsigned(arithmetic) > unsigned(ScalarCurveArithmetic::Float32Horner))
            return rstd::f64::NAN_.to_primitive();
        if (keys.is_empty())
            return 0;
        auto time = rstd::f64(start).max(rstd::f64(stop).min(rstd::f64(start + elapsed * speed))).to_primitive();
        auto key = keys[usize()];
        for (auto candidate : keys) {
            if (candidate.time > time)
                break;
            key = candidate;
        }
        if (arithmetic == ScalarCurveArithmetic::Double)
            return polynomial(key, time - key.time);
        if (!key.a && !key.b && !key.c)
            return key.d;
        return key.sample(time - key.time, arithmetic);
    }
    auto integral(Scalar begin, Scalar end) const -> Result<Scalar, UiError> {
        if (!valid() || !finite(begin) || !finite(end) || end < begin)
            return Err(UiError::InvalidValue);
        auto duration = (stop - start) / speed;
        if (!finite(duration))
            return Err(UiError::InvalidValue);
        Scalar result {};
        if (begin < 0)
            result += (rstd::f64(end).min(rstd::f64(0)).to_primitive() - begin) * sample(0);
        if (end > duration)
            result += (end - rstd::f64(begin).max(rstd::f64(duration)).to_primitive()) * sample(duration);
        auto lo = rstd::f64(begin).max(rstd::f64(0)).to_primitive();
        auto hi = rstd::f64(end).min(rstd::f64(duration)).to_primitive();
        if (hi > lo)
            segments(start + lo * speed, start + hi * speed, [&](ScalarCurveKey key, Scalar a, Scalar b) {
                auto primitive = [&](Scalar t) {
                    return (((key.a / 4 * t + key.b / 3) * t + key.c / 2) * t + key.d) * t;
                };
                result += (primitive(b) - primitive(a)) / speed;
            });
        if (!finite(result))
            return Err(UiError::InvalidValue);
        return Ok(result);
    }
    auto bounds() const -> Result<ScalarCurveRange, UiError> {
        if (!valid())
            return Err(UiError::InvalidValue);
        auto value = sample(0);
        ScalarCurveRange result { value, value };
        bool valid_values = finite(value);
        auto take = [&](Scalar v) {
            valid_values &= finite(v);
            result.minimum = rstd::f64(result.minimum).min(rstd::f64(v)).to_primitive();
            result.maximum = rstd::f64(result.maximum).max(rstd::f64(v)).to_primitive();
        };
        take(sample((stop - start) / speed));
        segments(start, stop, [&](ScalarCurveKey key, Scalar lo, Scalar hi) {
            take(polynomial(key, lo));
            take(polynomial(key, hi));
            auto scale =
                rstd::f64(key.a).abs().max(rstd::f64(key.b).abs().max(rstd::f64(key.c).abs())).to_primitive();
            if (!scale)
                return;
            auto a = 3 * (key.a / scale), b = 2 * (key.b / scale), c = key.c / scale;
            auto root = [&](Scalar t) {
                if (lo <= t && t <= hi)
                    take(polynomial(key, t));
            };
            if (!a) {
                if (b)
                    root(-c / b);
                return;
            }
            auto discriminant = b * b - 4 * a * c;
            if (discriminant < 0)
                return;
            auto sqrt = rstd::f64(discriminant).sqrt().to_primitive(), q = -.5 * (b + (b < 0 ? -sqrt : sqrt));
            if (!q)
                root(0);
            else {
                root(q / a);
                root(c / q);
            }
        });
        if (!valid_values)
            return Err(UiError::InvalidValue);
        return Ok(result);
    }
};
} // namespace vui
