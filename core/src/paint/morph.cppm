export module vui:paint.morph;
import :paint.path;
import :paint.rounded_polygon;
import :types;

using namespace rstd::prelude;

export namespace vui {
class Morph {
    struct CurvePair {
        detail::PolygonCubic from, to;
    };
    struct Data {
        Path from, to;
        Vec<CurvePair> curves;
    };
    rstd::sync::Arc<Data> data_;

    explicit Morph(rstd::sync::Arc<Data> data) : data_(rstd::move(data)) {}

  public:
    Morph(const Morph &other) : data_(other.data_.clone()) {}
    auto operator=(const Morph &other) -> Morph & {
        if (this != &other)
            data_ = other.data_.clone();
        return *this;
    }
    Morph(Morph &&) = default;
    auto operator=(Morph &&) -> Morph & = default;

    static auto create(const RoundedPolygon &from, const RoundedPolygon &to) -> Result<Morph, PolygonError>;
    auto path(Scalar progress) const -> Result<Path, PathError>;
};
} // namespace vui
