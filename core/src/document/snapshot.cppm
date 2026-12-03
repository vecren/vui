export module vui:document.snapshot;
import :scene.composition;
import :node.types;
import :diagnostics;
import :modifier.protocol;
import :persistent_index;
using namespace rstd::prelude;

export namespace vui {
class PaintedSubtree {
    struct Entry {
        RenderProperties properties;
        DisplayList content;
        Option<Index> parent;
    };
    Vec<Entry> entries_;
    friend class UiDocument;
};

struct MutationResult {
    Serial id{};
    Option<UiError> error;
};
class UiChildren {
    using Storage = rstd::sync::Arc<Vec<UiId>>;
    Option<Storage> ids_;

  public:
    UiChildren() = default;
    explicit UiChildren(Vec<UiId> ids) {
        if (!ids.is_empty())
            ids_ = Some(Storage::make(rstd::move(ids)));
    }
    UiChildren(const UiChildren &other) : ids_(other.ids_ ? Some(other.ids_->clone()) : None<Storage>()) {}
    auto operator=(const UiChildren &other) -> UiChildren & {
        if (this != &other)
            ids_ = other.ids_ ? Some(other.ids_->clone()) : None<Storage>();
        return *this;
    }
    UiChildren(UiChildren &&) = default;
    auto operator=(UiChildren &&) -> UiChildren & = default;
    auto as_slice() const -> slice<UiId> { return ids_ ? (*ids_)->as_slice() : slice<UiId>{}; }
    auto begin() const { return as_slice().begin(); }
    auto end() const { return as_slice().end(); }
    auto len() const -> usize { return ids_ ? (*ids_)->len() : usize(); }
    auto is_empty() const -> bool { return !ids_; }
    auto operator[](usize index) const -> const UiId & { return (**ids_)[index]; }
    auto same_storage(const UiChildren &other) const -> bool {
        return ids_ ? other.ids_ && Storage::ptr_eq(*ids_, *other.ids_) : !other.ids_;
    }
};
struct UiVisual {
    UiId id;
    RenderProperties properties;
    DisplayList content;
    UiChildren children;
    bool hit_test_visible{}, enabled{}, focusable{};
    Option<UiId> parent;
    Serial mount_generation{};
    Option<ViewportMetrics> viewport;
    Rect layout_bounds;
    Rect layout_rect;
    Option<Rect> layout_slot;
    bool hit_self{true};
    Option<Rect> text_input_area;
    ModifierGeometry content_geometry;
    UiChildren stacked_children;
    TextInputAction text_input_action{};
    auto stacking_children() const -> const UiChildren & {
        return stacked_children.is_empty() ? children : stacked_children;
    }
    auto stacking_order() const -> slice<UiId> {
        return stacking_children().as_slice();
    }
    auto content_position(Point local) const -> Option<Point> {
        auto inverse = content_geometry.local_to_node.inverse();
        if (inverse.is_none())
            return None();
        auto point = inverse->map(local);
        return finite(point.x) && finite(point.y) ? Some(point) : None<Point>();
    }
};
enum class RevealStatus { Contained, Partial, Hidden, NonInvertible };
struct BringIntoViewResult {
    RevealStatus status{RevealStatus::Contained};
    Index scrolled_viewports{};
};
struct UiMountState {
    bool mounted{};
    Serial generation{};
};
struct RelativeGeometry {
    Rect bounds, reference_bounds;
    Transform local_to_reference;
    Serial mount_generation{}, reference_generation{};
    bool visible{};
    auto operator==(const RelativeGeometry &) const -> bool = default;
};
struct FullCollectStats {
    Serial no_base{}, viewport_changed{}, layout_dirty{}, visual_full_dirty{}, unrecorded_base{}, input_request{};
    // Subset of the traversals above that did not record paint.
    Serial input_only{};
    auto total() const -> Serial {
        return no_base + viewport_changed + layout_dirty + visual_full_dirty + unrecorded_base + input_request;
    }
    void add(const FullCollectStats &other) {
        no_base += other.no_base;
        viewport_changed += other.viewport_changed;
        layout_dirty += other.layout_dirty;
        visual_full_dirty += other.visual_full_dirty;
        unrecorded_base += other.unrecorded_base;
        input_request += other.input_request;
        input_only += other.input_only;
    }
};
struct LayoutDirtyOrigin {
    UiId node{};
    const char *operation{"initial_or_unknown"}, *modifier{""};
    rstd::source_location element, component;
};
struct FullCollectSample {
    Serial revision{}, layout_revision{}, base_revision{}, base_layout_revision{};
    bool recording{}, base_recorded{};
    FullCollectStats reasons;
    Serial nodes{}, paints{};
    LayoutDirtyOrigin origin;
};
class UiCollectTrace {
    friend class UiDocument;
    struct Source {
        UiId id{};
        rstd::source_location element, component;
    };
    Vec<Source> sources_;
    Vec<FullCollectSample> samples_;
    LayoutDirtyOrigin pending_;
    Serial dropped_{};

  public:
    void set_source(UiId id, rstd::source_location element, rstd::source_location component) {
        while (sources_.len() <= usize(id.slot))
            sources_.push(Source{});
        sources_[usize(id.slot)] = {id, element, component};
        if (pending_.node == id) {
            pending_.element = element;
            pending_.component = component;
        }
    }
    auto samples() const -> slice<FullCollectSample> { return samples_.as_slice(); }
    auto dropped() const -> Serial { return dropped_; }
    void clear() { samples_.clear(); dropped_ = 0; }
};
struct UpdateStats {
    Serial measurements{}, recordings{}, text_layouts{}, arrangements{}, layout_passes{};
    Serial measure_cache_hits{}, arrange_cache_hits{};
    Serial collected_nodes{}, geometry_overrides{};
    FullCollectStats full_collect;
    void add(UpdateStats other) {
        measurements += other.measurements;
        recordings += other.recordings;
        text_layouts += other.text_layouts;
        arrangements += other.arrangements;
        layout_passes += other.layout_passes;
        measure_cache_hits += other.measure_cache_hits;
        arrange_cache_hits += other.arrange_cache_hits;
        collected_nodes += other.collected_nodes;
        geometry_overrides += other.geometry_overrides;
        full_collect.add(other.full_collect);
    }
};
struct UpdateTimings {
    Serial document{}, revision{}, layout_revision{};
    CpuTiming update, layout, paint, collect;
    UpdateStats work;
    Option<UiError> error;
};
template <class Snapshot>
auto visual_to_parent(const Snapshot &snapshot, const UiVisual &node) -> Transform {
    const auto *parent = node.parent ? snapshot.get(*node.parent) : nullptr;
    return parent ? parent->properties.child_transform * node.properties.transform : node.properties.transform;
}
template <class Snapshot> auto surface_transform(const Snapshot &snapshot, UiId id) -> Result<Transform, UiError> {
    Transform result;
    auto cursor = Some(id);
    unsigned depth{};
    while (cursor.is_some() && depth++ < 256) {
        auto node = snapshot.get(*cursor);
        if (!node)
            return Err(UiError::InvalidId);
        result = visual_to_parent(snapshot, *node) * result;
        cursor = node->parent;
    }
    if (cursor.is_some() || !result.valid())
        return Err(UiError::InvalidValue);
    return Ok(result);
}
template <class Snapshot>
auto content_surface_transform(const Snapshot &snapshot, UiId id) -> Result<Transform, UiError> {
    auto node = snapshot.get(id);
    if (!node)
        return Err(UiError::InvalidId);
    auto outer = surface_transform(snapshot, id);
    if (outer.is_err())
        return Err(outer.unwrap_err());
    auto transform = outer.unwrap() * node->content_geometry.local_to_node;
    return transform.valid() ? Result<Transform, UiError>(Ok(transform))
                             : Result<Transform, UiError>(Err(UiError::InvalidValue));
}
template <class Snapshot>
auto between_transform(const Snapshot &snapshot, UiId from, UiId to) -> Result<Transform, UiError> {
    auto source = surface_transform(snapshot, from), target = surface_transform(snapshot, to);
    if (source.is_err())
        return Err(source.unwrap_err());
    if (target.is_err())
        return Err(target.unwrap_err());
    auto inverse = target.unwrap().inverse();
    if (inverse.is_none())
        return Err(UiError::InvalidValue);
    auto ancestors = [&](UiId id) {
        Vec<UiId> result;
        for (auto cursor = Some(id); cursor.is_some();) {
            result.push(UiId(*cursor));
            cursor = snapshot.get(*cursor)->parent;
        }
        return result;
    };
    auto source_path = ancestors(from), target_path = ancestors(to);
    auto source_end = source_path.len(), target_end = target_path.len();
    while (source_end != usize() && target_end != usize() &&
           source_path[source_end - usize(1)] == target_path[target_end - usize(1)]) {
        --source_end;
        --target_end;
    }
    if (source_end != source_path.len()) {
        Transform local_source, local_target;
        const bool share_child_space = source_end != usize{} && target_end != usize{};
        auto accumulate = [&](const auto &path, usize count) {
            Transform local;
            for (usize i{}; i < count; ++i) {
                const auto &node = *snapshot.get(path[i]);
                const auto edge = share_child_space && i + usize(1) == count
                                      ? node.properties.transform
                                      : visual_to_parent(snapshot, node);
                local = edge * local;
            }
            return local;
        };
        local_source = accumulate(source_path, source_end);
        local_target = accumulate(target_path, target_end);
        auto local_inverse = local_target.inverse();
        if (local_inverse.is_some())
            return Ok(*local_inverse * local_source);
    }
    return Ok(*inverse * source.unwrap());
}
template <class Snapshot>
auto between_content_transform(const Snapshot &snapshot, UiId from, UiId to) -> Result<Transform, UiError> {
    auto source = snapshot.get(from), target = snapshot.get(to);
    if (!source || !target)
        return Err(UiError::InvalidId);
    auto outer = between_transform(snapshot, from, to);
    if (outer.is_err())
        return Err(outer.unwrap_err());
    auto inverse = target->content_geometry.local_to_node.inverse();
    if (inverse.is_none())
        return Err(UiError::InvalidValue);
    auto transform = *inverse * outer.unwrap() * source->content_geometry.local_to_node;
    return transform.valid() ? Result<Transform, UiError>(Ok(transform))
                             : Result<Transform, UiError>(Err(UiError::InvalidValue));
}
template <class Snapshot>
auto relative_geometry(const Snapshot &snapshot, UiId from, UiId to) -> Option<RelativeGeometry> {
    auto source = snapshot.get(from), reference = snapshot.get(to);
    if (!source || !reference)
        return None();
    auto transform = between_transform(snapshot, from, to);
    if (transform.is_err())
        return None();
    bool visible = true;
    UiId targets[]{from, to};
    for (auto id : targets) {
        auto cursor = Some(id);
        unsigned depth{};
        while (cursor.is_some() && depth++ < 256) {
            auto node = snapshot.get(*cursor);
            if (!node)
                return None();
            visible = visible && node->properties.visible;
            cursor = node->parent;
        }
        if (cursor.is_some())
            return None();
    }
    return Some(RelativeGeometry{source->layout_bounds, reference->layout_bounds, transform.unwrap(),
                                 source->mount_generation, reference->mount_generation, visible});
}
class UiDocument;
class UiUpdate {
    struct Tree {
        Vec<UiVisual> visuals;
        Vec<Index> indices;
    };
    struct Data {
        Serial document{}, revision{};
        Option<UiId> root;
        rstd::sync::Arc<Tree> tree;
        UpdateStats stats;
        Serial layout_revision{};
        Option<UpdateTimings> timings;
        Option<Serial> animation_time;
        bool recorded{};
        detail::PersistentIndex<UiVisual> overrides;
        Serial input_eligibility_revision{};
    };
    rstd::sync::Arc<Data> data_;
    explicit UiUpdate(Data data) : data_(rstd::sync::Arc<Data>::make(rstd::move(data))) {}
    friend class UiDocument;

  public:
    UiUpdate(const UiUpdate &other) : data_(other.data_.clone()) {}
    auto operator=(const UiUpdate &other) -> UiUpdate & {
        if (this != &other)
            data_ = other.data_.clone();
        return *this;
    }
    UiUpdate(UiUpdate &&) = default;
    auto operator=(UiUpdate &&) -> UiUpdate & = default;
    auto document() const -> Serial { return data_->document; }
    auto revision() const -> Serial { return data_->revision; }
    auto input_eligibility_revision() const -> Serial { return data_->input_eligibility_revision; }
    auto root() const -> Option<UiId> { return data_->root; }
    class Visuals {
        const Data *data_;
        explicit Visuals(const Data &data) : data_(&data) {}
        friend class UiUpdate;

      public:
        auto len() const -> usize { return data_->tree->visuals.len(); }
        auto is_empty() const -> bool { return len() == usize(); }
        auto operator[](usize index) const -> const UiVisual & {
            const auto &base = data_->tree->visuals[index];
            if (auto changed = data_->overrides.get(base.id.slot))
                return *changed;
            return base;
        }
        struct Iterator {
            const Data *data;
            usize index;
            auto operator*() const -> const UiVisual & { return Visuals(*data)[index]; }
            auto operator++() -> Iterator & { ++index; return *this; }
            auto operator!=(const Iterator &other) const -> bool { return index != other.index; }
        };
        auto begin() const -> Iterator { return {data_, {}}; }
        auto end() const -> Iterator { return {data_, len()}; }
    };
    auto visuals() const -> Visuals { return Visuals(*data_); }
    auto changes_from(const UiUpdate &base) const -> Option<Vec<UiId>> {
        const auto &next = *data_;
        const auto &previous = *base.data_;
        if (!rstd::sync::Arc<Tree>::ptr_eq(next.tree, previous.tree))
            return None();
        Vec<UiId> nodes;
        next.overrides.diff(previous.overrides, [&](Index slot) {
            auto index = next.tree->indices[usize(slot)];
            nodes.push(UiId(next.tree->visuals[usize(index)].id));
        });
        return Some(rstd::move(nodes));
    }
    auto stats() const -> UpdateStats { return data_->stats; }
    auto timings() const -> Option<UpdateTimings> { return data_->timings; }
    auto layout_revision() const -> Serial { return data_->layout_revision; }
    auto animation_sample_time() const -> Option<Serial> { return data_->animation_time; }
    auto layout_rect(UiId id) const -> Result<Rect, UiError> {
        auto node = get(id);
        if (!node)
            return Err(UiError::InvalidId);
        return Ok(Rect(node->layout_rect));
    }
    auto layout_slot(UiId id) const -> Result<Option<Rect>, UiError> {
        auto node = get(id);
        if (!node)
            return Err(UiError::InvalidId);
        return Ok(Option<Rect>(node->layout_slot));
    }
    auto local_to_surface(UiId id) const -> Result<Transform, UiError> { return surface_transform(*this, id); }
    auto transform_to(UiId from, UiId to) const -> Result<Transform, UiError> {
        return between_transform(*this, from, to);
    }
    auto content_to_surface(UiId id) const -> Result<Transform, UiError> {
        return content_surface_transform(*this, id);
    }
    auto content_transform_to(UiId from, UiId to) const -> Result<Transform, UiError> {
        return between_content_transform(*this, from, to);
    }
    auto map_point(UiId from, UiId to, Point point) const -> Result<Point, UiError> {
        auto transform = transform_to(from, to);
        if (transform.is_err())
            return Err(transform.unwrap_err());
        auto mapped = transform.unwrap().map(point);
        if (!finite(mapped.x) || !finite(mapped.y))
            return Err(UiError::InvalidValue);
        return Ok(mapped);
    }
    auto visual_index(UiId id) const -> Option<usize> {
        const auto &data = *data_;
        const auto &tree = *data.tree;
        if (!id.valid() || id.session != data.document || usize(id.slot) >= tree.indices.len())
            return None();
        auto index = tree.indices[usize(id.slot)];
        if (index == ~Index{})
            return None();
        return tree.visuals[usize(index)].id == id ? Some(usize(index)) : None<usize>();
    }
    auto get(UiId id) const -> const UiVisual * {
        const auto &data = *data_;
        if (auto changed = data.overrides.get(id.slot); changed && changed->id == id)
            return changed;
        const auto &tree = *data.tree;
        if (!id.valid() || id.session != data.document || usize(id.slot) >= tree.indices.len())
            return nullptr;
        const auto index = tree.indices[usize(id.slot)];
        if (index == ~Index{})
            return nullptr;
        const auto &visual = tree.visuals[usize(index)];
        return visual.id == id ? &visual : nullptr;
    }
};

class InputSnapshot {
    struct Data {
        UiUpdate base;
        Vec<UiVisual> changes;
        Serial revision, input_eligibility_revision;
        Data(UiUpdate value, Vec<UiVisual> updates, Serial rev, Serial eligibility)
            : base(rstd::move(value)), changes(rstd::move(updates)), revision(rev),
              input_eligibility_revision(eligibility) {}
    };
    rstd::sync::Arc<Data> data_;
    friend class UiDocument;
    static auto freeze(UiUpdate base) -> rstd::sync::Arc<Data> {
        auto revision = base.revision();
        auto eligibility = base.input_eligibility_revision();
        return rstd::sync::Arc<Data>::make(rstd::move(base), Vec<UiVisual>{}, revision, eligibility);
    }
    InputSnapshot(UiUpdate base, Vec<UiVisual> changes, Serial revision, Serial eligibility)
        : data_(rstd::sync::Arc<Data>::make(rstd::move(base), rstd::move(changes), revision, eligibility)) {}

  public:
    InputSnapshot(UiUpdate base) : data_(freeze(rstd::move(base))) {}
    InputSnapshot(const InputSnapshot &other) : data_(other.data_.clone()) {}
    auto operator=(const InputSnapshot &other) -> InputSnapshot & {
        data_ = other.data_.clone();
        return *this;
    }
    InputSnapshot(InputSnapshot &&) = default;
    auto operator=(InputSnapshot &&) -> InputSnapshot & = default;
    auto document() const -> Serial { return data_->base.document(); }
    auto revision() const -> Serial { return data_->revision; }
    auto layout_revision() const -> Serial { return data_->base.layout_revision(); }
    auto input_eligibility_revision() const -> Serial { return data_->input_eligibility_revision; }
    auto root() const -> Option<UiId> { return data_->base.root(); }
    struct Visuals {
        const InputSnapshot *snapshot;
        struct Iterator {
            const InputSnapshot *snapshot;
            usize index;
            auto operator*() const -> const UiVisual & {
                return *snapshot->get(snapshot->data_->base.visuals()[index].id);
            }
            auto operator++() -> Iterator & {
                ++index;
                return *this;
            }
            auto operator!=(const Iterator &other) const -> bool { return index != other.index; }
        };
        auto begin() const -> Iterator { return {snapshot, {}}; }
        auto end() const -> Iterator { return {snapshot, snapshot->data_->base.visuals().len()}; }
        auto len() const -> usize { return snapshot->data_->base.visuals().len(); }
    };
    auto visuals() const -> Visuals { return {this}; }
    auto get(UiId id) const -> const UiVisual * {
        for (const auto &node : data_->changes)
            if (node.id == id)
                return &node;
        return data_->base.get(id);
    }
    auto layout_rect(UiId id) const -> Result<Rect, UiError> {
        auto node = get(id);
        if (!node)
            return Err(UiError::InvalidId);
        return Ok(Rect(node->layout_rect));
    }
    auto layout_slot(UiId id) const -> Result<Option<Rect>, UiError> {
        auto node = get(id);
        if (!node)
            return Err(UiError::InvalidId);
        return Ok(Option<Rect>(node->layout_slot));
    }
    auto local_to_surface(UiId id) const -> Result<Transform, UiError> { return surface_transform(*this, id); }
    auto transform_to(UiId from, UiId to) const -> Result<Transform, UiError> {
        return between_transform(*this, from, to);
    }
    auto content_to_surface(UiId id) const -> Result<Transform, UiError> {
        return content_surface_transform(*this, id);
    }
    auto content_transform_to(UiId from, UiId to) const -> Result<Transform, UiError> {
        return between_content_transform(*this, from, to);
    }
    auto map_point(UiId from, UiId to, Point point) const -> Result<Point, UiError> {
        auto transform = transform_to(from, to);
        if (transform.is_err())
            return Err(transform.unwrap_err());
        auto mapped = transform.unwrap().map(point);
        if (!finite(mapped.x) || !finite(mapped.y))
            return Err(UiError::InvalidValue);
        return Ok(mapped);
    }
};

} // namespace vui
