export module vui:paint.gradient;
import :types;
import :memory;

using namespace rstd::prelude;

export namespace vui {
enum class GradientKind { Linear,
                          Radial };
enum class GradientSpread { Pad,
                            Repeat,
                            Reflect };
enum class GradientInterpolation { LinearRgb,
                                   Srgb };

struct GradientChannels {
    float r, g, b, a;
};

struct GradientStop {
    Scalar offset {};
    Color color;
    // Additional alpha that preserves the stop's interpolation color.
    float opacity { 1 };
    auto channels(GradientInterpolation interpolation) const -> GradientChannels;
};

struct GradientMapping {
    Transform to_gradient;
    Point direction;
    Scalar start_radius, end_radius;
    bool tangent_periodic;
};

class Gradient {
    struct Data {
        GradientKind kind;
        Point start, end;
        Scalar start_radius, end_radius;
        MemoryVector<GradientStop> stops;
        GradientSpread spread;
        GradientInterpolation interpolation;
    };
    rstd::sync::Arc<Data> data_;

    explicit Gradient(rstd::sync::Arc<Data> data) : data_(rstd::move(data)) {}
    static auto create(GradientKind kind, Point start, Scalar start_radius, Point end, Scalar end_radius,
                       slice<GradientStop> stops, GradientSpread spread, GradientInterpolation interpolation)
        -> Result<Gradient, UiError>;

  public:
    static constexpr Index max_stops = 256;

    Gradient(const Gradient &other) : data_(other.data_.clone()) {}
    auto operator=(const Gradient &other) -> Gradient & {
        if (this != &other)
            data_ = other.data_.clone();
        return *this;
    }
    Gradient(Gradient &&) = default;
    auto operator=(Gradient &&) -> Gradient & = default;

    // Stop offsets are nondecreasing. Equal offsets define a hard edge.
    static auto linear(Point start, Point end, slice<GradientStop> stops, GradientSpread spread = GradientSpread::Pad,
                       GradientInterpolation interpolation = GradientInterpolation::LinearRgb)
        -> Result<Gradient, UiError>;
    static auto radial(Point start, Scalar start_radius, Point end, Scalar end_radius, slice<GradientStop> stops,
                       GradientSpread spread = GradientSpread::Pad,
                       GradientInterpolation interpolation = GradientInterpolation::LinearRgb)
        -> Result<Gradient, UiError>;

    // Maps target positions into normalized gradient space with the first center at the origin.
    auto mapping(Transform to_target) const -> Option<GradientMapping>;
    auto kind() const -> GradientKind { return data_->kind; }
    auto start() const -> Point { return data_->start; }
    auto end() const -> Point { return data_->end; }
    auto start_radius() const -> Scalar { return data_->start_radius; }
    auto end_radius() const -> Scalar { return data_->end_radius; }
    auto stops() const -> slice<GradientStop> { return data_->stops.as_slice(); }
    auto spread() const -> GradientSpread { return data_->spread; }
    auto interpolation() const -> GradientInterpolation { return data_->interpolation; }
};

struct GradientPaint {
    Gradient gradient;
    // Maps gradient coordinates into the Canvas's current local coordinates.
    Transform transform;
    Color modulation;

    explicit GradientPaint(Gradient value, Transform to_local = {}, Color modulation = { 1, 1, 1, 1 })
        : gradient(rstd::move(value)), transform(to_local), modulation(modulation) {}

    auto valid() const -> bool { return modulation.valid() && transform.inverse().is_some(); }
};
} // namespace vui
