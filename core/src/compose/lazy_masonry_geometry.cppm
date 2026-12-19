export module vui.compose:lazy_masonry_geometry;
import :types;
import vui;

using namespace rstd::prelude;

export namespace vui::compose::detail {

struct MasonryPlacement {
    Index lane;
    Scalar start, extent;
};

class LazyMasonryGeometry {
    static constexpr Index none = ~Index {};
    struct Contribution {
        Scalar measured {};
        Index replaced {};
        auto operator+(Contribution other) const -> Contribution {
            return { measured + other.measured, replaced + other.replaced };
        }
    };
    struct Correction {
        Index item, left { none }, right { none };
        Contribution value, sum;
    };
    struct Measurement {
        Index lane;
        Scalar extent;
    };
    Index count_ {};
    rstd::collections::BTreeMap<Index, Measurement> measured_;
    Vec<Correction> corrections_;
    Vec<Index> roots_;
    Scalar estimate_ {}, spacing_ {};

    static auto priority(Index index) -> Index;
    auto at(Index index) const -> const Correction & { return corrections_[usize(index)]; }
    auto at(Index index) -> Correction & { return corrections_[usize(index)]; }
    auto sum(Index index) const -> Contribution { return index == none ? Contribution {} : at(index).sum; }
    void update(Index index);
    auto correct(Index root, Index item, Contribution value) -> Index;
    void record(Index item, const Measurement &value);
    auto lane_prefix(Index lane, Index item) const -> Scalar;
    auto shortest_before(Index item) const -> Index;
    auto next_in_lane(Index lane, Index begin) const -> Index;
    auto first_after(Index lane, Index begin, Scalar offset) const -> Index;
    auto last_item(Index lane) const -> Index;

  public:
    auto count() const -> Index { return count_; }
    auto lane_count() const -> Index { return Index(roots_.len().to_primitive()); }
    auto measured_items() const -> Vec<Index>;
    auto configure(Index count, Index lanes, Scalar estimate, Scalar spacing, Index stable_prefix = 0)
        -> Result<empty, UiError>;
    auto measure(Index item, Scalar extent) -> Result<bool, UiError>;
    auto item(Index index) const -> Option<MasonryPlacement>;
    auto measurement_lane(Index index) const -> Index;
    auto extent() const -> Scalar;
    auto shortest_extent() const -> Scalar;
    auto anchor_at(Scalar offset) const -> Option<Index>;
    auto lane_anchor(Index lane, Scalar offset) const -> Option<Index>;
    auto intersecting(Scalar begin, Scalar end) const -> Vec<Index>;
};
}
