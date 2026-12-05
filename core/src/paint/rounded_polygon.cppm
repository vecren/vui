export module vui:paint.rounded_polygon;
import :paint.path;
import :types;

using namespace rstd::prelude;

namespace vui::detail {
struct PolygonCubic {
    Point start, control1, control2, end;
    auto point(Scalar progress) const -> Point;
    void split(Scalar progress, PolygonCubic &before, PolygonCubic &after) const;
};

struct PolygonFeature {
    Index first {}, count {};
    bool corner {}, convex {};
};

struct RoundedPolygonData {
    Vec<PolygonCubic> cubics;
    Vec<PolygonFeature> features;
    Point center;
    Rect bounds;
};
}

export namespace vui {
enum class PolygonError { InvalidValue,
                          InvalidContour,
                          Limit };

struct CornerRounding {
    Scalar radius {}, smoothing {};
};

class Morph;

class RoundedPolygon {
    rstd::sync::Arc<detail::RoundedPolygonData> data_;

    explicit RoundedPolygon(rstd::sync::Arc<detail::RoundedPolygonData> data) : data_(rstd::move(data)) {}
    friend class Morph;

  public:
    RoundedPolygon(const RoundedPolygon &other) : data_(other.data_.clone()) {}
    auto operator=(const RoundedPolygon &other) -> RoundedPolygon & {
        if (this != &other)
            data_ = other.data_.clone();
        return *this;
    }
    RoundedPolygon(RoundedPolygon &&) = default;
    auto operator=(RoundedPolygon &&) -> RoundedPolygon & = default;
    auto same_instance(const RoundedPolygon &other) const -> bool {
        return rstd::sync::Arc<detail::RoundedPolygonData>::ptr_eq(data_, other.data_);
    }

    static auto create(slice<Point> vertices, CornerRounding rounding = {}, slice<CornerRounding> per_vertex = {},
                       Option<Point> center = {}) -> Result<RoundedPolygon, PolygonError>;
    auto transformed(Transform transform) const -> Result<RoundedPolygon, PolygonError>;
    auto normalized() const -> Result<RoundedPolygon, PolygonError>;
    // Fits the outline's cubic starts and midpoints to radius .5 around center (.5, .5).
    auto radially_normalized() const -> Result<RoundedPolygon, PolygonError>;
    auto bounds() const -> Rect { return data_->bounds; }
    // Conservative distance from center() enclosing the contour at any rotation.
    auto rotation_radius() const -> Scalar;
    auto center() const -> Point { return data_->center; }
    auto path() const -> Result<Path, PathError>;
};
}
