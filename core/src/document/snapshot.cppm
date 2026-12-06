export module vui:document.snapshot;
import :memory;
import :document.memory;
import :scene.composition;
import :node.types;
import :diagnostics;
import :modifier.protocol;
import :persistent_index;
import :text.links;
import :document.reveal;
using namespace rstd::prelude;

export namespace vui {
class PaintedSubtree {
    struct Entry {
        RenderProperties properties;
        DisplayList content;
        Option<Index> parent;
    };
    detail::DocumentVector<Entry> entries_ { detail::document_allocator() };
    friend class UiDocument;
};

struct MutationResult {
    Serial id {};
    Option<UiError> error;
};
class UiChildren {
    using Storage = rstd::sync::Arc<Vec<UiId, ref<rstd::dyn<rstd::alloc::Allocator>>>>;
    Option<Storage> ids_;

  public:
    UiChildren() = default;
    explicit UiChildren(Vec<UiId> ids) {
        if (!ids.is_empty())
            ids_ = Some(rstd::move(ids).into_arc());
    }
    static auto from_owned(MemoryVector<UiId> ids) -> UiChildren {
        UiChildren result;
        if (!ids.is_empty())
            result.ids_ = Some(rstd::move(ids).into_arc());
        return result;
    }
    UiChildren(const UiChildren &other) : ids_(other.ids_ ? Some(other.ids_->clone()) : None<Storage>()) {}
    auto operator=(const UiChildren &other) -> UiChildren & {
        if (this != &other)
            ids_ = other.ids_ ? Some(other.ids_->clone()) : None<Storage>();
        return *this;
    }
    UiChildren(UiChildren &&) = default;
    auto operator=(UiChildren &&) -> UiChildren & = default;
    auto as_slice() const -> slice<UiId> { return ids_ ? (*ids_)->as_slice() : slice<UiId> {}; }
    auto begin() const { return as_slice().begin(); }
    auto end() const { return as_slice().end(); }
    auto len() const -> usize { return ids_ ? (*ids_)->len() : usize(); }
    auto is_empty() const -> bool { return !ids_; }
    auto operator[](usize index) const -> const UiId & { return (**ids_)[index]; }
    auto same_storage(const UiChildren &other) const -> bool {
        return ids_ ? other.ids_ && Storage::ptr_eq(*ids_, *other.ids_) : !other.ids_;
    }
};
struct ModifierHitRegion {
    NodeStateKey role;
    Transform node_to_local;
    Size size;
    usize enclosing_clips;
    bool accepts_input { true };
    Size measured_size;
    bool visible { true };
    auto operator==(const ModifierHitRegion &) const -> bool = default;
};
struct ModifierHitClip {
    Clip clip;
    Transform node_to_local;
    auto operator==(const ModifierHitClip &) const -> bool = default;
};
struct ModifierHitGeometry {
    detail::DocumentVector<ModifierHitRegion> regions { detail::document_allocator() };
    detail::DocumentVector<ModifierHitClip> clips { detail::document_allocator() };

    auto find(NodeStateKey role) const -> const ModifierHitRegion * {
        for (const auto &region : regions)
            if (region.role == role)
                return &region;
        return nullptr;
    }
    auto inside_clips(Point local, usize count) const -> bool {
        for (usize index {}; index < count; ++index)
            if (!clips[index].clip.contains(clips[index].node_to_local.map(local)))
                return false;
        return true;
    }
    auto contains(const ModifierHitRegion &region, Point host_local) const -> bool {
        const Rect bounds { 0, 0, region.size.width, region.size.height };
        return bounds.contains(region.node_to_local.map(host_local)) && inside_clips(host_local, region.enclosing_clips);
    }
    auto same_geometry(const ModifierHitGeometry &other) const -> bool {
        return regions.as_slice() == other.regions.as_slice() && clips.as_slice() == other.clips.as_slice();
    }
};
class ModifierHitData {
    using Storage = rstd::sync::Arc<ModifierHitGeometry>;
    Option<Storage> value_;

  public:
    ModifierHitData() = default;
    explicit ModifierHitData(ModifierHitGeometry geometry)
        : value_(Some(Storage::make_in(detail::document_allocator(), rstd::move(geometry)))) {}
    ModifierHitData(const ModifierHitData &other) : value_(other ? Some(other.value_->clone()) : None<Storage>()) {}
    auto operator=(ModifierHitData other) -> ModifierHitData & {
        value_ = rstd::move(other.value_);
        return *this;
    }
    ModifierHitData(ModifierHitData &&) = default;
    explicit operator bool() const { return bool(value_); }
    auto get() const -> const ModifierHitGeometry * { return value_ ? &**value_ : nullptr; }
    auto operator->() const -> const ModifierHitGeometry * { return get(); }
    auto same_storage(const ModifierHitData &other) const -> bool {
        return value_ ? other.value_ && Storage::ptr_eq(*value_, *other.value_) : !other.value_;
    }
};
struct UiVisual {
    UiId id;
    RenderProperties properties;
    DisplayList content;
    UiChildren children;
    bool hit_test_visible {}, enabled {}, focusable {};
    Option<UiId> parent;
    Serial mount_generation {};
    Option<ViewportMetrics> viewport;
    Rect layout_bounds;
    Rect layout_rect;
    Option<Rect> layout_slot;
    bool hit_self { true };
    Option<Rect> text_input_area;
    ModifierGeometry content_geometry;
    UiChildren stacked_children;
    TextInputAction text_input_action {};
    TextLinkProjection text_links;
    Point text_links_origin;
    Serial text_links_revision {}; // Nonzero for declared links even when none are visible.
    ModifierHitData modifier_hit;
    Transform layer_content_transform;
    bool layer_content_visible { true };
    auto child_space_transform() const -> Transform {
        return layer_content_transform * properties.child_transform;
    }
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
    auto text_link_at(Point local) const -> Option<Serial> {
        if (text_links.links().is_empty())
            return None();
        const auto inverse = text_links_to_node().inverse();
        return inverse ? text_links.hit(inverse->map(local)) : None<Serial>();
    }
    auto text_links_to_node() const -> Transform {
        return content_geometry.local_to_node * Transform { .tx = text_links_origin.x, .ty = text_links_origin.y };
    }
};
enum class RevealStatus { Contained,
                          Partial,
                          Hidden,
                          NonInvertible };
struct BringIntoViewResult {
    RevealStatus status { RevealStatus::Contained };
    Index scrolled_viewports {};
};
struct UiMountState {
    bool mounted {};
    Serial generation {};
};
struct RelativeGeometry {
    Rect bounds, reference_bounds;
    Transform local_to_reference;
    Serial mount_generation {}, reference_generation {};
    bool visible {};
    auto operator==(const RelativeGeometry &) const -> bool = default;
};
struct ModifierCoordinates {
    Size measured_size, size;
    Transform local_to_node, local_to_surface;
    Option<Rect> visible_bounds;
    Serial mount_generation {};
    auto operator==(const ModifierCoordinates &) const -> bool = default;
};
struct UpdateStats {
    Serial measurements {}, recordings {}, text_layouts {}, arrangements {}, layout_passes {};
    Serial measure_cache_hits {}, arrange_cache_hits {};
    Serial collected_nodes {}, geometry_overrides {};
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
    Serial document {}, revision {}, layout_revision {};
    CpuTiming update, layout, paint, collect;
    UpdateStats work;
    Option<UiError> error;
};
template <class Snapshot>
auto visual_to_parent(const Snapshot &snapshot, const UiVisual &node) -> Transform {
    const auto *parent = node.parent ? snapshot.get(*node.parent) : nullptr;
    return parent ? parent->child_space_transform() * node.properties.transform : node.properties.transform;
}
template <class Snapshot>
auto surface_transform(const Snapshot &snapshot, UiId id) -> Result<Transform, UiError> {
    Transform result;
    auto cursor = Some(id);
    while (cursor) {
        auto node = snapshot.get(*cursor);
        if (!node)
            return Err(UiError::InvalidId);
        result = visual_to_parent(snapshot, *node) * result;
        cursor = node->parent;
    }
    if (!result.valid())
        return Err(UiError::InvalidValue);
    return Ok(result);
}
template <class Snapshot>
auto visible_surface_bounds(const Snapshot &snapshot, UiId id, Rect local, Transform local_to_node = {},
                            Option<usize> modifier_clips = {}) -> Option<Rect> {
    if (!local.valid() || local.width <= 0 || local.height <= 0)
        return None();
    DocumentRevealRegion region(local);
    if (local_to_node != Transform {} && region.map(local_to_node).is_err())
        return None();
    for (;;) {
        const auto *node = snapshot.get(id);
        if (!node || !node->properties.visible || node->properties.opacity == 0)
            return None();
        const auto &properties = node->properties;
        auto apply = [&](const Clip &clip, Transform transform) {
            if (!clip.enabled)
                return true;
            const auto inverse = transform.inverse();
            return inverse && region.map(*inverse).is_ok() && region.clip(clip.bounds()).is_ok() &&
                   region.map(transform).is_ok();
        };
        if (modifier_clips && node->modifier_hit) {
            for (usize i {}; i < *modifier_clips; ++i) {
                const auto &clip = node->modifier_hit->clips[i];
                const auto transform = clip.node_to_local.inverse();
                if (!transform || !apply(clip.clip, *transform))
                    return None();
            }
        }
        if (!apply(properties.clip, properties.clip_transform) ||
            !apply(properties.layout_clip, properties.layout_clip_transform) || region.points.is_empty() ||
            region.map(visual_to_parent(snapshot, *node)).is_err())
            return None();
        if (!node->parent) {
            const auto bounds = region.bounds();
            return bounds.is_ok() && bounds->width > 0 && bounds->height > 0 ? Some(Rect(*bounds)) : None<Rect>();
        }
        id = *node->parent;
        const auto *parent = snapshot.get(id);
        if (parent && !parent->layer_content_visible)
            return None();
        if (modifier_clips) {
            *modifier_clips = parent && parent->modifier_hit ? parent->modifier_hit->clips.len() : usize {};
        }
    }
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
        const bool share_child_space = source_end != usize {} && target_end != usize {};
        auto accumulate = [&](const auto &path, usize count) {
            Transform local;
            for (usize i {}; i < count; ++i) {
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
    UiId targets[] { from, to };
    for (auto id : targets) {
        auto cursor = Some(id);
        while (cursor) {
            auto node = snapshot.get(*cursor);
            if (!node)
                return None();
            visible = visible && node->properties.visible && (*cursor == id || node->layer_content_visible);
            cursor = node->parent;
        }
    }
    return Some(RelativeGeometry { source->layout_bounds, reference->layout_bounds, transform.unwrap(), source->mount_generation, reference->mount_generation, visible });
}
template <class Snapshot>
auto modifier_coordinates(const Snapshot &snapshot, UiId source, NodeStateKey role) -> Option<ModifierCoordinates> {
    const auto *visual = snapshot.get(source);
    const auto *position = visual && visual->modifier_hit ? visual->modifier_hit->find(role) : nullptr;
    if (!position)
        return None();
    const auto local = position->node_to_local.inverse();
    auto surface = surface_transform(snapshot, source);
    if (!local || surface.is_err())
        return None();
    const auto mapping = surface.unwrap() * *local;
    if (!mapping.valid())
        return None();
    const Rect bounds { 0, 0, position->size.width, position->size.height };
    auto visible = position->visible
                       ? visible_surface_bounds(snapshot, source, bounds, *local, Some(usize(position->enclosing_clips)))
                       : None<Rect>();
    return Some(ModifierCoordinates { position->measured_size, position->size, *local, mapping,
                                      rstd::move(visible), visual->mount_generation });
}
class UiDocument;
class UiUpdate {
    struct Order {
        detail::DocumentVector<Index> slots { detail::document_allocator() };
        detail::DocumentMap<Index, usize> indices = detail::DocumentMap<Index, usize>::make_in(detail::document_allocator());
    };
    struct Tree {
        rstd::sync::OnceLock<Order> order;
    };
    struct Data {
        Serial document {}, revision {};
        Option<UiId> root;
        rstd::sync::Arc<Tree> tree;
        UpdateStats stats;
        Serial layout_revision {};
        Option<UpdateTimings> timings;
        Option<Serial> animation_time;
        bool recorded {};
        detail::PersistentIndex<UiVisual, MemoryKind::Document> nodes;
        Serial input_eligibility_revision {};
        usize count {};
        Serial full_epoch {};
        Serial hit_revision {}, topology_revision {};

        auto get(UiId id) const -> const UiVisual * {
            if (!id.valid() || id.session != document)
                return nullptr;
            const auto *visual = nodes.get(id.slot);
            return visual && visual->id == id ? visual : nullptr;
        }
        auto order() const -> const Order & {
            return *tree->order.get_or_init([this] {
                Order result;
                result.slots.reserve(count);
                result.indices.reserve(count);
                auto visit = [&](auto &self, UiId id) -> void {
                    const auto *visual = get(id);
                    if (!visual || result.indices.insert(id.slot, result.slots.len()))
                        rstd::panic("vui invalid snapshot topology");
                    result.slots.push(Index(id.slot));
                    for (auto child : visual->children)
                        self(self, child);
                };
                if (root)
                    visit(visit, *root);
                if (result.slots.len() != count)
                    rstd::panic("vui invalid snapshot count");
                return result;
            });
        }
    };
    rstd::sync::Arc<Data> data_;
    explicit UiUpdate(Data data)
        : data_(rstd::sync::Arc<Data>::make_in(detail::document_allocator(), rstd::move(data))) {}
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
    auto hit_revision() const -> Serial { return data_->hit_revision; }
    auto topology_revision() const -> Serial { return data_->topology_revision; }
    auto root() const -> Option<UiId> { return data_->root; }
    class Visuals {
        const Data *data_;
        explicit Visuals(const Data &data) : data_(&data) {}
        friend class UiUpdate;

      public:
        auto len() const -> usize { return data_->count; }
        auto is_empty() const -> bool { return len() == usize(); }
        auto operator[](usize index) const -> const UiVisual & {
            return *data_->nodes.get(data_->order().slots[index]);
        }
        struct Iterator {
            const Data *data;
            usize index;
            auto operator*() const -> const UiVisual & { return Visuals(*data)[index]; }
            auto operator++() -> Iterator & {
                ++index;
                return *this;
            }
            auto operator!=(const Iterator &other) const -> bool { return index != other.index; }
        };
        auto begin() const -> Iterator { return { data_, {} }; }
        auto end() const -> Iterator { return { data_, len() }; }
    };
    auto visuals() const -> Visuals { return Visuals(*data_); }
    auto changes_from(const UiUpdate &base) const -> Option<Vec<UiId>> {
        const auto &next = *data_;
        const auto &previous = *base.data_;
        if (next.document != previous.document || next.full_epoch != previous.full_epoch)
            return None();
        Vec<UiId> nodes;
        next.nodes.diff(previous.nodes, [&](Index slot) {
            const auto *old = previous.nodes.get(slot);
            const auto *now = next.nodes.get(slot);
            if (old && (!now || old->id != now->id))
                nodes.push(UiId(old->id));
            if (now)
                nodes.push(UiId(now->id));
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
        if (!get(id))
            return None();
        auto index = data_->order().indices.get(id.slot);
        return index ? Some(usize(**index)) : None<usize>();
    }
    auto get(UiId id) const -> const UiVisual * { return data_->get(id); }
};

class InputSnapshot {
    UiUpdate update_;
    friend class UiDocument;

  public:
    InputSnapshot(UiUpdate update) : update_(rstd::move(update)) {}
    auto document() const -> Serial { return update_.document(); }
    auto revision() const -> Serial { return update_.revision(); }
    auto layout_revision() const -> Serial { return update_.layout_revision(); }
    auto input_eligibility_revision() const -> Serial { return update_.input_eligibility_revision(); }
    auto hit_revision() const -> Serial { return update_.hit_revision(); }
    auto topology_revision() const -> Serial { return update_.topology_revision(); }
    auto root() const -> Option<UiId> { return update_.root(); }
    using Visuals = UiUpdate::Visuals;
    auto visuals() const -> Visuals { return update_.visuals(); }
    auto get(UiId id) const -> const UiVisual * { return update_.get(id); }
    auto layout_rect(UiId id) const -> Result<Rect, UiError> { return update_.layout_rect(id); }
    auto layout_slot(UiId id) const -> Result<Option<Rect>, UiError> { return update_.layout_slot(id); }
    auto local_to_surface(UiId id) const -> Result<Transform, UiError> { return update_.local_to_surface(id); }
    auto transform_to(UiId from, UiId to) const -> Result<Transform, UiError> {
        return update_.transform_to(from, to);
    }
    auto content_to_surface(UiId id) const -> Result<Transform, UiError> {
        return update_.content_to_surface(id);
    }
    auto content_transform_to(UiId from, UiId to) const -> Result<Transform, UiError> {
        return update_.content_transform_to(from, to);
    }
    auto map_point(UiId from, UiId to, Point point) const -> Result<Point, UiError> {
        return update_.map_point(from, to, point);
    }
};

} // namespace vui
