export module vui.compose:lazy_masonry_geometry;
import :types;

using namespace rstd::prelude;

export namespace vui::compose::detail {

struct MasonryPlacement {
    Index lane;
    Scalar start, extent;
};

class LazyMasonryGeometry {
    static constexpr Index none = ~Index{};
    struct Item {
        Index lane{}, left{none}, right{none};
        Scalar extent{}, sum{};
        bool bound{}, positive{};
    };

    Vec<Item> items_;
    Vec<Index> roots_;
    Scalar estimate_{}, spacing_{};

    static auto priority(Index index) -> Index;
    auto at(Index index) const -> const Item & { return items_[usize(index)]; }
    auto at(Index index) -> Item & { return items_[usize(index)]; }
    auto sum(Index index) const -> Scalar { return index == none ? 0 : at(index).sum; }
    auto advance(Index index) const -> Scalar { return at(index).extent + spacing_; }
    void update(Index index);
    auto insert(Index root, Index item) -> Index;
    auto erase(Index root, Index item) -> Index;
    auto merge(Index left, Index right) -> Index;
    auto lane_prefix(Index lane, Index item) const -> Scalar;
    auto shortest_before(Index item) const -> Index;
    auto first_after(Index root, Scalar prefix, Scalar offset) const -> Index;
    auto last_item(Index root) const -> Index;
    void collect(Index root, Scalar prefix, Scalar begin, Scalar end, Vec<Index> &out) const;

  public:
    auto count() const -> Index { return Index(items_.len().to_primitive()); }
    auto lane_count() const -> Index { return Index(roots_.len().to_primitive()); }
    // Only unchanged items in the stable prefix can keep their measurements and lane.
    auto configure(Index count, Index lanes, Scalar estimate, Scalar spacing, Index stable_prefix = 0)
        -> Result<empty, UiError>;
    auto measure(Index item, Scalar extent) -> Result<bool, UiError>;
    auto item(Index index) const -> Option<MasonryPlacement>;
    auto measurement_lane(Index index) const -> Index {
        return at(index).bound ? at(index).lane : shortest_before(index);
    }
    auto extent() const -> Scalar;
    auto shortest_extent() const -> Scalar;
    auto anchor_at(Scalar offset) const -> Option<Index>;
    auto intersecting(Scalar begin, Scalar end) const -> Vec<Index>;
};
}
