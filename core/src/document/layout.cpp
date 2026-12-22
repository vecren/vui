module vui;
import :document.interface;
import :document.memory;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {
namespace {
auto gap_extent(Scalar gap, usize count) -> Scalar {
    return count > usize(1) ? gap * static_cast<Scalar>((count - usize(1)).to_primitive()) : 0;
}

struct LinearPlacement {
    Scalar offset {}, extra_gap {};
};

auto distribute_space(MainAxisArrangement arrangement, Scalar space, usize count) -> LinearPlacement {
    const auto n = static_cast<Scalar>(count.to_primitive());
    switch (arrangement) {
    case MainAxisArrangement::Start:
        return {};
    case MainAxisArrangement::Center:
        return { space / 2, 0 };
    case MainAxisArrangement::End:
        return { space, 0 };
    case MainAxisArrangement::SpaceBetween:
        return { 0, n > 1 ? space / (n - 1) : 0 };
    case MainAxisArrangement::SpaceAround:
        return { space / (2 * n), space / n };
    case MainAxisArrangement::SpaceEvenly:
        return { space / (n + 1), space / (n + 1) };
    }
    return {};
}
}

auto UiDocument::layout_slot(UiId id) const -> Result<Option<Rect>, UiError> {
    const auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    if (layout_dirty_ || !mounted(id))
        return Err(UiError::LayoutPending);
    return Ok(Option<Rect>(node->arranged_slot));
}

auto UiDocument::reposition_child(UiRelation relation, Point origin) -> Result<empty, UiError> {
    if (layout_active_ || painting_ || evaluating_ || editing_ || routing_)
        return Err(UiError::Routing);
    auto parent = resolve(relation.parent);
    auto child = resolve(relation.child);
    if (!parent || !child || child->parent != Some(relation.parent) || child->relation_generation != relation.generation)
        return Err(UiError::InvalidId);
    if (!child->arranged_slot || parent->arrange_dirty || !mounted(relation.parent))
        return Err(UiError::LayoutPending);
    if (!child->layout_local_size)
        return Err(UiError::InvalidValue);
    auto slot = *child->arranged_slot;
    auto padding = parent->modifiers.is_empty() ? effective_style(*parent).layout.padding : Scalar(0);
    slot.x = origin.x + padding;
    slot.y = origin.y + padding;
    if (!slot.valid())
        return Err(UiError::InvalidValue);
    if (slot != *child->arranged_slot) {
        child->position = aligned_position({ slot.x, slot.y }, *child->layout_local_size, child->measured, effective_style(*child).layout);
        child->arranged_slot = Some(slot);
        changed(false, Some(relation.child));
    }
    return Ok(empty {});
}

void UiDocument::dirty_measure(UiId id) {
    auto cursor = Some(id);
    while (cursor.is_some()) {
        auto node = resolve(*cursor);
        if (!node)
            break;
        node->intrinsic_size = None();
        node->measure_dirty = true;
        node->arrange_dirty = true;
        node->subtree_arrange_dirty = true;
        cursor = node->parent;
    }
}

void UiDocument::dirty_arrange(UiId id) {
    auto node = resolve(id);
    node->arrange_dirty = true;
    auto cursor = Some(id);
    while (cursor.is_some()) {
        auto ancestor = resolve(*cursor);
        ancestor->subtree_arrange_dirty = true;
        cursor = ancestor->parent;
    }
}

void UiDocument::request_layout(UiId id) {
    auto &node = *resolve(id);
    if (!node.pending_layout) {
        node.pending_layout = true;
        pending_layout_.push(UiId(id));
    }
    layout_again_ = true;
    layout_requester_ = Some(id);
}

void UiDocument::apply_layout_requests() {
    auto requests = rstd::exchange(pending_layout_, detail::DocumentVector<UiId>(detail::document_allocator()));
    for (auto id : requests) {
        auto node = resolve(id);
        if (node) {
            node->pending_layout = false;
            dirty_measure(id);
        }
    }
}

auto UiDocument::layout_failure(LayoutDiagnostic diagnostic, UiError error) -> Option<UiError> {
    const auto id = diagnostic.node;
    layout_diagnostics_.push(rstd::move(diagnostic));
    dirty_measure(id);
    return Some(error);
}

struct UiDocument::MeasureContext final : DocumentMeasureContext<LayoutMeasureContext> {
    UiDocument &document;
    Node &node;
    UiId id;
    bool intrinsic;
    detail::DocumentVector<bool> visited { detail::document_allocator() };
    MeasureContext(UiDocument &d, Node &n, UiId i, bool probe)
        : DocumentMeasureContext(d.measure_padding_), document(d), node(n), id(i), intrinsic(probe) {
        for (usize j {}; j < node.children.len(); ++j)
            visited.push(false);
    }
    auto node_id() const -> UiId override { return id; }
    auto style() const -> LayoutStyle override {
        auto value = effective_style(node).layout;
        if (!node.modifiers.is_empty())
            value.padding = 0;
        return value;
    }
    auto parent_viewport_constraints() const -> Option<LayoutConstraints> override {
        auto parent = node.parent ? document.resolve(*node.parent) : nullptr;
        if (!parent || !parent->viewport)
            return None();
        auto &viewport = **parent->viewport;
        if (!intrinsic)
            viewport.child_measures_bounds = true;
        return viewport.measure_bounds;
    }
    auto child_relation(usize index) const -> Result<UiRelation, UiError> override {
        if (index >= node.children.len())
            return Err(UiError::MissingChild);
        auto child = node.children[index];
        return Ok(UiRelation { id, child, document.resolve(child)->relation_generation });
    }
    auto child_count() const -> usize override { return node.children.len(); }
    auto child_id(usize index) const -> Result<UiId, UiError> override {
        if (index >= node.children.len())
            return Err(UiError::MissingChild);
        return Ok(UiId(node.children[index]));
    }
    auto child_parent_data(usize index) const -> const ParentData * override {
        return index < node.children.len() ? &document.resolve(node.children[index])->parent_data : nullptr;
    }
    auto measure_child_with_padding(usize index, LayoutConstraints constraints, const PaddingValues &key, Insets value)
        -> Result<Size, UiError> override {
        if (!key.is_measured() || !value.valid_padding()) {
            error = Some(UiError::InvalidValue);
            return Err(*error);
        }
        DocumentPaddingScope scope(padding, padding.extend(Some(PaddingValues(key)), value));
        return measure_child(index, constraints);
    }
    auto measure_child(usize index, LayoutConstraints constraints) -> Result<Size, UiError> override {
        if (error.is_some() && *error != UiError::LayoutPending)
            return Err(*error);
        if (index >= child_count() || !constraints.valid()) {
            error = intrinsic ? Some(UiError::InvalidValue)
                              : document.layout_failure({ id, LayoutIssue::InvalidChild, "measure_child"_str, index >= child_count() ? "out_of_bounds"_str : "invalid_constraints"_str, Some(usize(index)) });
            return Err(*error);
        }
        const auto child = node.children[index];
        auto measured = intrinsic ? document.measure_intrinsic(child, constraints)
                                  : [&]() -> Result<Size, UiError> {
            if (auto failure = document.measure(child, constraints))
                return Err(*failure);
            return Ok(Size(document.resolve(child)->desired));
        }();
        if (measured.is_err()) {
            error = Some(measured.unwrap_err());
            return Err(*error);
        }
        visited[index] = true;
        return measured;
    }
    auto skip_hidden_child(usize index) -> Result<empty, UiError> override {
        if (error)
            return Err(*error);
        if (index >= child_count() || effective_style(*document.resolve(node.children[index])).visible) {
            error = intrinsic ? Some(UiError::InvalidValue)
                              : document.layout_failure({ id, LayoutIssue::InvalidChild, "skip_hidden_child"_str, index >= child_count() ? "out_of_bounds"_str : "visible_child"_str, Some(usize(index)) });
            return Err(*error);
        }
        visited[index] = true;
        return Ok(empty {});
    }
    auto measuring_intrinsics() const -> bool override { return intrinsic; }
    auto measure_intrinsic_child(usize index, LayoutConstraints constraints) -> Result<Size, UiError> override {
        if (index >= child_count() || !constraints.valid())
            return Err(UiError::InvalidValue);
        reads_padding = true;
        return document.measure_intrinsic(node.children[index], constraints);
    }
    auto subcompose_measurements(LayoutMeasurements measurements) -> Result<empty, UiError> override {
        if (intrinsic)
            return Err(UiError::InvalidValue);
        return document.require_measurement_subcomposition(id, rstd::move(measurements));
    }
    void request_layout() override {
        if (!intrinsic)
            document.request_layout(id);
    }
    auto missing_child() const -> Option<usize> {
        for (usize index {}; index < visited.len(); ++index)
            if (!visited[index])
                return Some(usize(index));
        return None();
    }
};

struct UiDocument::ArrangeContext final : LayoutArrangeContext {
    UiDocument &document;
    Node &node;
    UiId id;
    Scalar padding;
    detail::DocumentVector<bool> visited { detail::document_allocator() };
    Option<UiError> error;
    Option<DocumentLayoutTextLinks> text_links;
    ArrangeContext(UiDocument &d, Node &n, UiId i, Scalar p)
        : document(d), node(n), id(i), padding(p) {
        for (usize j {}; j < node.children.len(); ++j)
            visited.push(false);
    }
    auto node_id() const -> UiId override { return id; }
    auto style() const -> LayoutStyle override {
        auto value = effective_style(node).layout;
        if (!node.modifiers.is_empty())
            value.padding = 0;
        return value;
    }
    auto child_relation(usize index) const -> Result<UiRelation, UiError> override {
        if (index >= node.children.len())
            return Err(UiError::MissingChild);
        auto child = node.children[index];
        return Ok(UiRelation { id, child, document.resolve(child)->relation_generation });
    }
    auto child_count() const -> usize override { return node.children.len(); }
    auto child_id(usize index) const -> Result<UiId, UiError> override {
        if (index >= node.children.len())
            return Err(UiError::MissingChild);
        return Ok(UiId(node.children[index]));
    }
    auto child_parent_data(usize index) const -> const ParentData * override {
        return index < node.children.len() ? &document.resolve(node.children[index])->parent_data : nullptr;
    }
    auto desired_child(usize index) -> Result<Size, UiError> override {
        if (error.is_some())
            return Err(*error);
        if (index >= child_count()) {
            error = document.layout_failure({ id, LayoutIssue::InvalidChild, "desired_child"_str, "out_of_bounds"_str, Some(usize(index)) });
            return Err(*error);
        }
        return Ok(Size(document.resolve(node.children[index])->desired));
    }
    auto child_text(usize index) -> Result<TextPlacement, UiError> override {
        if (index >= child_count())
            return Err(UiError::MissingChild);
        const auto &child = *document.resolve(node.children[index]);
        if (child.text.is_none())
            return Err(UiError::InvalidValue);
        if (!child.modifiers.is_empty() && !visited[index])
            return Err(UiError::LayoutPending);
        const auto &text = **child.text;
        if (text.dirty || text.layout.is_none())
            return Err(UiError::LayoutPending);
        return Ok(TextPlacement { *text.layout, text_origin(child), child.modifiers.is_empty() ? Transform {} : child.modifier_content_transform });
    }
    auto set_text_input_area(Option<Rect> area) -> Result<empty, UiError> override {
        if (area.is_some() && !area->valid())
            return Err(UiError::InvalidValue);
        if (area.is_some()) {
            area->x += padding;
            area->y += padding;
        }
        if (area.is_some() && !node.modifiers.is_empty()) {
            auto mapping = node.modifier_content_transform;
            Point corners[] { mapping.map({ area->x, area->y }), mapping.map({ area->x + area->width, area->y }), mapping.map({ area->x, area->y + area->height }), mapping.map({ area->x + area->width, area->y + area->height }) };
            auto left = corners[0].x, right = left, top = corners[0].y, bottom = top;
            for (auto point : corners) {
                left = rstd::cmp::min(left, point.x);
                right = maximum(right, point.x);
                top = rstd::cmp::min(top, point.y);
                bottom = maximum(bottom, point.y);
            }
            area = Some(Rect { left, top, right - left, bottom - top });
        }
        node.layout_has_text_input_area = true;
        node.layout_text_input_area = area;
        return Ok(empty {});
    }
    auto set_text_link_projection(TextLinkProjection projection, Serial source_revision) -> Result<empty, UiError> override {
        if (!source_revision || node.text)
            return Err(UiError::InvalidValue);
        text_links = Some(DocumentLayoutTextLinks { rstd::move(projection), { padding, padding }, source_revision });
        return Ok(empty {});
    }
    void request_paint() override { node.paint_dirty = true; }
    auto invalid_child(usize index, ref<str> operation, ref<str> reason) -> Result<empty, UiError> {
        if (index >= child_count())
            reason = "out_of_bounds"_str;
        else if (visited[index])
            reason = "already_placed"_str;
        error = document.layout_failure({ id, LayoutIssue::InvalidChild, operation, reason, Some(usize(index)) });
        return Err(*error);
    }
    auto arrange_child(usize index, Rect slot) -> Result<empty, UiError> override {
        if (error.is_some())
            return Err(*error);
        if (index >= child_count() || visited[index] || !slot.valid())
            return invalid_child(index, "arrange_child"_str, "invalid_slot"_str);
        slot.x += padding;
        slot.y += padding;
        error = document.arrange(node.children[index], slot);
        if (error.is_some())
            return Err(*error);
        visited[index] = true;
        return Ok(empty {});
    }
    auto place_child(usize index, LayoutPlacement placement) -> Result<empty, UiError> override {
        if (error.is_some())
            return Err(*error);
        if (index >= child_count() || visited[index] || !placement.valid())
            return invalid_child(index, "place_child"_str, "invalid_placement"_str);
        placement.slot.x += padding;
        placement.slot.y += padding;
        auto child = node.children[index];
        DocumentPaddingScope scope(document.measure_padding_, document.resolve(child)->measure_padding);
        error = document.measure(child,
                                 { Some(placement.local_size.width), Some(placement.local_size.height), placement.local_size.width, placement.local_size.height });
        if (error.is_none())
            error = document.arrange(child, placement.slot, Some(placement));
        if (error.is_some())
            return Err(*error);
        visited[index] = true;
        return Ok(empty {});
    }
    auto skip_hidden_child(usize index) -> Result<empty, UiError> override {
        if (error)
            return Err(*error);
        if (index >= child_count() || visited[index] || effective_style(*document.resolve(node.children[index])).visible)
            return invalid_child(index, "skip_hidden_child"_str, "visible_child"_str);
        visited[index] = true;
        return Ok(empty {});
    }
    auto set_clip(Clip clip) -> Result<empty, UiError> override {
        if (!clip.valid()) {
            error = document.layout_failure({ id, LayoutIssue::InvalidChild, "set_clip"_str, "invalid_clip"_str });
            return Err(*error);
        }
        clip.shape.bounds.x += padding;
        clip.shape.bounds.y += padding;
        node.layout_clip = clip;
        node.layout_clip_transform = node.modifiers.is_empty() ? Transform {} : node.modifier_content_transform;
        return Ok(empty {});
    }
    void request_layout() override { document.request_layout(id); }
    auto missing_child() const -> Option<usize> {
        for (usize index {}; index < visited.len(); ++index)
            if (!visited[index])
                return Some(usize(index));
        return None();
    }
};

struct UiDocument::MeasureDraft {
    UiDocument &document;
    const PreparedEdit *edit {};
    const EditMeasureView *preview {};
    bool content_only {};
    Index depth {}, work {};

    auto entry(UiId id) const -> const PreparedEdit::Entry * {
        auto index = edit ? edit->indices_.get(id) : None<usize>();
        return index ? &edit->entries_[*index] : nullptr;
    }
    auto preview_entry(UiId id) const -> const EditMeasureView::Entry * {
        auto index = preview ? preview->indices.get(id) : None<usize>();
        return index ? &preview->entries[*index] : nullptr;
    }
    auto base_style(UiId id, const Node *node) const -> NodeStyle {
        if (const auto *staged = preview_entry(id))
            return staged->style;
        const auto *staged = entry(id);
        return staged && staged->style ? *staged->style : node ? node->style
                                                               : NodeStyle {};
    }
    auto parent_data(UiId id, const Node *node) const -> const ParentData * {
        if (const auto *staged = preview_entry(id); staged && staged->parent_data)
            return staged->parent_data;
        if (const auto *staged = entry(id); staged && staged->parent_data)
            return &*staged->parent_data;
        return node ? &node->parent_data : nullptr;
    }
    auto style(UiId id, const Node *node) const -> NodeStyle {
        auto base = base_style(id, node);
        return node ? effective_style(*node, base) : base;
    }
    auto modifier_count(UiId id, const Node *node) const -> usize {
        const auto *staged = preview_entry(id);
        return staged && staged->modifiers ? staged->modifiers->len() : node ? node->modifiers.len()
                                                                             : usize();
    }
    struct ModifierContext final : DocumentModifierMeasure {
        MeasureDraft &draft;
        UiId id;
        usize next;
        MeasureMode mode;
        NodeStateKey key;
        bool called {};
        ModifierContext(MeasureDraft &owner, UiId node, usize index, MeasureMode pass, NodeStateKey role)
            : DocumentModifierMeasure(owner.document.measure_padding_), draft(owner), id(node), next(index), mode(pass), key(role) {}
        auto node_id() const -> UiId override { return id; }
        auto role() const -> NodeStateKey override { return key; }
        auto measuring_intrinsics() const -> bool override { return true; }
        auto measure_content(LayoutConstraints limits) -> Result<Size, UiError> override {
            if (called || !limits.valid()) {
                error = Some(UiError::InvalidValue);
                return Err(*error);
            }
            called = true;
            auto result = draft.measure_modifier(id, next, limits, mode);
            if (result.is_err())
                error = Some(result.unwrap_err());
            return result;
        }
    };
    auto measure_modifier(UiId id, usize index, LayoutConstraints limits, MeasureMode mode) -> Result<Size, UiError> {
        auto *node = document.resolve(id);
        auto *staged = preview_entry(id);
        if (index == modifier_count(id, node))
            return document.measure_content_impl<true>(id, limits, mode, this);
        if (++work > 1'000'000 || index >= usize(256))
            return Err(UiError::Limit);
        if (staged && staged->modifiers) {
            const auto &modifier = (*staged->modifiers)[index];
            ModifierContext context(*this, id, index + usize(1), mode, modifier.role);
            return measure_modifier_step(context, limits, [&](auto &next, auto constraints) {
                return (*modifier.measure)(next, constraints);
            });
        }
        auto &modifier = node->modifiers[index];
        if (!modifier.binding.alive())
            return Err(UiError::Cancelled);
        ModifierContext context(*this, id, index + usize(1), mode, modifier.role);
        return measure_modifier_step(context, limits, [&](auto &next, auto constraints) {
            return modifier.receiver->layout() ? modifier.receiver->measure(next, constraints)
                                               : next.measure_content(constraints);
        });
    }
    auto measure(UiId id, LayoutConstraints constraints, MeasureMode mode = MeasureMode::Normal) -> Result<Size, UiError> {
        if (depth == 256 || ++work > 1'000'000)
            return Err(UiError::Limit);
        ++depth;
        auto size = document.measure_node_impl<true>(id, constraints, mode, this);
        --depth;
        return size;
    }
};

auto UiDocument::measure_prepared(const PreparedEdit &edit, UiNodeRef root, LayoutConstraints constraints)
    -> Result<Size, UiError> {
    if (routing_ || editing_ || painting_ || evaluating_)
        return Err(UiError::Routing);
    if (edit.document_ != this || !edit.lifetime_.alive() || edit.base_ != revision_)
        return Err(UiError::StaleBase);
    if (!edit.access_.valid(session_))
        return Err(UiError::PropertyOwned);
    const auto id = edit.id(root);
    if (!id.valid())
        return Err(UiError::InvalidId);
    if (!constraints.valid())
        return Err(UiError::InvalidValue);
    evaluating_ = true;
    ReadScope reading(*this);
    return MeasureDraft { *this, &edit }.measure(id, constraints);
}

auto UiDocument::measure_edit(const UiEditBatch &edit, UiNodeRef root, LayoutConstraints constraints)
    -> Result<Size, UiError> {
    return measure_edit_impl(edit, root, constraints, false);
}

auto UiDocument::measure_edit_content(const UiEditBatch &edit, UiNodeRef root, LayoutConstraints constraints)
    -> Result<Size, UiError> {
    return measure_edit_impl(edit, root, constraints, true);
}

auto UiDocument::measure_edit_impl(const UiEditBatch &edit, UiNodeRef root, LayoutConstraints constraints, bool content_only)
    -> Result<Size, UiError> {
    if (routing_ || editing_ || painting_ || measuring_edit_ || (evaluating_ && !layout_active_))
        return Err(UiError::Routing);
    if (!constraints.valid())
        return Err(UiError::InvalidValue);
    struct ReadGuard {
        UiDocument &document;
        bool was_evaluating;
        ~ReadGuard() {
            document.evaluating_ = was_evaluating;
            document.measuring_edit_ = false;
        }
    } guard { *this, evaluating_ };
    evaluating_ = measuring_edit_ = true;
    EditMeasureView preview;
    auto staged = stage_measure_view(edit, root, preview);
    if (staged.is_err())
        return Err(staged.unwrap_err());
    MeasureDraft draft { *this, nullptr, &preview, content_only };
    return content_only ? measure_content_impl<true>(preview.root, constraints, MeasureMode::Normal, &draft)
                        : draft.measure(preview.root, constraints);
}

auto UiDocument::measure_content(UiId id, LayoutConstraints limits, MeasureMode mode) -> Result<Size, UiError> {
    const bool intrinsic = mode != MeasureMode::Normal;
    auto &node = *resolve(id);
    if (!node.viewport)
        return measure_content_impl<false>(id, limits, mode, nullptr);

    // Modifiers size the viewport. Only its scrolling content gets an unbounded axis.
    auto &viewport = **node.viewport;
    if (viewport.requires_bounds &&
        ((viewport.axes.horizontal && !limits.max_width) || (viewport.axes.vertical && !limits.max_height))) {
        if (!intrinsic)
            layout_failure({ id, LayoutIssue::ConstraintConflict, "measure"_str, "unbounded_viewport"_str }, UiError::InvalidValue);
        return Err(UiError::InvalidValue);
    }
    if (!intrinsic) {
        if (viewport.child_measures_bounds && viewport.measure_bounds != Some(limits))
            for (auto child : node.children) {
                resolve(child)->intrinsic_size = None();
                resolve(child)->measure_dirty = true;
            }
        viewport.measure_bounds = Some(limits);
    }
    auto inner = limits;
    if (viewport.axes.horizontal)
        inner.max_width = None();
    if (viewport.axes.vertical)
        inner.max_height = None();
    auto content = measure_content_impl<false>(id, inner, mode, nullptr);
    if (content.is_err())
        return content;
    const Size size {
        limits.max_width && !viewport.options.fit_width ? *limits.max_width : bounded(content->width, limits.min_width, limits.max_width),
        limits.max_height && !viewport.options.fit_height ? *limits.max_height : bounded(content->height, limits.min_height, limits.max_height),
    };
    if (!intrinsic)
        node.modifier_content_desired = size;
    return Ok(size);
}

template <bool Draft>
auto UiDocument::measure_content_impl(UiId id, LayoutConstraints inner, MeasureMode mode, MeasureDraft *draft)
    -> Result<Size, UiError> {
    const bool intrinsic = mode != MeasureMode::Normal;
    auto *node = resolve(id);
    const auto *entry = Draft ? draft->entry(id) : nullptr;
    const auto *preview = Draft ? draft->preview_entry(id) : nullptr;
    if (!intrinsic && !Draft) {
        auto subcomposed = require_subcomposition(id, inner);
        if (subcomposed.is_err())
            return Err(subcomposed.unwrap_err());
        if (*subcomposed)
            return Ok(Size(**subcomposed));
    }
    if constexpr (Draft) {
        if (preview && node && !(draft->content_only && id == draft->preview->root)) {
            auto receiver = node->subcomposition.upgrade();
            if (receiver && receiver->get()->guard.alive()) {
                const auto &state = *receiver->get();
                if (!preview->mount_unchanged || state.mount != node->mount_generation || state.measurement_driven ||
                    state.request || state.completed != Some(inner) || preview->children.len() != node->children.len())
                    return Err(UiError::InvalidValue);
                for (usize i {}; i < preview->children.len(); ++i)
                    if (preview->children[i] != node->children[i])
                        return Err(UiError::InvalidValue);
            }
        }
    }
    const auto style = (Draft ? draft->style(id, node) : effective_style(*node)).layout;
    const auto children = preview ? preview->children.as_slice() : entry ? entry->children.as_slice()
                                                                         : node->children.as_slice();
    const auto kind = preview ? preview->kind : entry ? entry->kind
                                                      : node->kind;
    auto fail = [&](LayoutIssue issue, ref<str> reason, UiError error = UiError::LayoutFailed, Option<usize> child = {}) -> Result<Size, UiError> {
        if (!intrinsic && !Draft)
            layout_failure({ id, issue, "measure"_str, reason, child }, error);
        return Err(error);
    };
    Size desired;
    const TextContent *text_value = node && node->text ? &**node->text : nullptr;
    const ImageContent *image_value = node && node->image ? &**node->image : nullptr;
    if (entry) {
        if (entry->text && !entry->text_links_only)
            text_value = &**entry->text;
        else if (entry->created && kind == LayoutKind::Text)
            text_value = entry->reuse_storage ? &draft->edit->rebound_text_[*entry->rebound_content]
                                              : &**entry->fresh->text;
        if (entry->image)
            image_value = &**entry->image;
        else if (entry->created && kind == LayoutKind::Image)
            image_value = entry->reuse_storage ? &draft->edit->rebound_image_[*entry->rebound_content]
                                               : &**entry->fresh->image;
    }
    if (preview) {
        if (preview->fresh_text || preview->text)
            text_value = preview->fresh_text ? preview->fresh_text : &**preview->text;
        if (preview->fresh_image || preview->image)
            image_value = preview->fresh_image ? preview->fresh_image : &**preview->image;
    }
    if (text_value) {
        if (text_service_.is_none())
            return Err(UiError::TextServiceMissing);
        const auto &text = *text_value;
        auto *stored = !intrinsic && !Draft ? &**node->text : nullptr;
        const bool elide_line = text.wrap == TextWrap::None && text.max_lines == 1 &&
                                text.overflow == TextOverflow::Ellipsis;
        const bool needs_width = text.auto_size || text.wrap != TextWrap::None || text.alignment != TextAlignment::Natural ||
                                 elide_line || text.overflow == TextOverflow::EllipsisIfSuffixExceedsWidth;
        auto wrap_width = needs_width ? inner.max_width : None<Scalar>();
        auto fit_height = text.auto_size.is_some() ? inner.max_height : None<Scalar>();
        Option<TextLayout> probed;
        if (text.dirty || text.layout.is_none() || text.width != wrap_width || text.height != fit_height) {
            if (!Draft)
                ++stats_.text_layouts;
            TextRequest request { text.value.as_str(),
                                  text.family.as_str(),
                                  text.language.as_str(),
                                  text.size,
                                  wrap_width,
                                  text.direction,
                                  text.wrap,
                                  text.bold,
                                  text.italic,
                                  text.alignment,
                                  text.line_spacing };
            request.line_height = text.line_height;
            request.line_advance = text.line_advance;
            request.line_height_alignment = text.line_height_alignment;
            request.hinting = text.hinting;
            request.character_spacing = text.character_spacing;
            request.spacing = text.spacing;
            request.max_lines = text.max_lines;
            // A single unwrapped line never exceeds its line count, but can exceed its width.
            request.overflow = elide_line && wrap_width ? TextOverflow::EllipsisIfSuffixExceedsWidth : text.overflow;
            request.height = fit_height;
            request.auto_size = text.auto_size;
            request.source = text.source;
            request.line_breaks = text.line_breaks;
            request.whitespace = text.whitespace;
            request.tab_stop_distance = text.tab_stop_distance;
            request.weight = text.weight;
            if (text.boundaries.present())
                request.boundaries = &text.boundaries;
            else if (text.layout.is_some() && text.layout->text() == text.value.as_str())
                request.boundaries = &text.layout->boundaries();
            request.inline_objects = text.inline_images.objects();
            request.font_spans = text.font_spans;
            auto result = (*text_service_)->layout(request);
            if (result.is_err()) {
                if (stored)
                    stored->error = Some(result.unwrap_err());
                return Err(UiError::TextLayoutFailed);
            }
            auto size = result->font_size();
            if (result->inline_objects() != text.inline_images.objects() || result->font_spans() != text.font_spans ||
                result->line_breaks() != text.line_breaks ||
                result->tab_stop_distance() != text.tab_stop_distance ||
                (text.hinting != GlyphHinting::Default && result->hinting() != text.hinting) ||
                (text.line_advance != TextLineAdvance::LineBox && result->line_advance() != text.line_advance) ||
                (text.line_height.is_some() && (result->line_height() != text.line_height ||
                                                result->line_height_alignment() != text.line_height_alignment)) ||
                (text.auto_size.is_some() &&
                 (size.is_none() || *size < text.auto_size->minimum || *size > text.auto_size->maximum))) {
                if (stored)
                    stored->error = Some(TextError::Unsupported);
                return Err(UiError::TextLayoutFailed);
            }
            auto resolved_spacing = text.spacing.resolve(size.unwrap_or(text.size), text.character_spacing);
            if (result->character_spacing() != text.character_spacing || result->spacing() != text.spacing ||
                resolved_spacing.is_err() || result->resolved_character_spacing() != resolved_spacing.unwrap()) {
                if (stored)
                    stored->error = Some(TextError::Unsupported);
                return Err(UiError::TextLayoutFailed);
            }
            if (!stored) {
                probed = Some(rstd::move(result).unwrap());
            } else {
                if (!text.links.spans().is_empty()) {
                    auto projection = text.links.project(*result);
                    if (projection.is_err()) {
                        stored->error = Some(projection.unwrap_err());
                        return Err(UiError::TextLayoutFailed);
                    }
                    stored->link_projection = rstd::move(projection).unwrap();
                    invalidate_input(id);
                }
                stored->layout = Some(rstd::move(result).unwrap());
                stored->width = wrap_width;
                stored->height = fit_height;
                stored->error = None();
                stored->dirty = false;
                node->paint_dirty = true;
            }
        }
        auto bounds = (probed ? *probed : *text.layout).logical_bounds();
        desired = { bounds.width, bounds.height };
    }
    if (image_value)
        desired = image_value->descriptor().natural_size();

    if ((node && node->layout_strategy) || kind == LayoutKind::Custom ||
        (kind == LayoutKind::Item && !children.is_empty())) {
        if (Draft || !node->layout_strategy)
            return fail(LayoutIssue::Strategy, "missing_strategy"_str);
        MeasureContext context(*this, *node, id, intrinsic);
        auto result = (*node->layout_strategy)->measure(context, inner);
        if (!intrinsic)
            node->subtree_reads_padding |= context.reads_padding;
        if (context.error.is_some())
            return Err(*context.error);
        if (result.is_err())
            return fail(LayoutIssue::Strategy, "strategy_error"_str, result.unwrap_err());
        if (auto index = context.missing_child())
            return fail(LayoutIssue::MissingChild, "unmeasured"_str, UiError::LayoutFailed, index);
        desired = result.unwrap();
    } else {
        const bool row = kind == LayoutKind::Row;
        const bool column = kind == LayoutKind::Column;
        const auto main_limit = row ? inner.max_width : column ? inner.max_height
                                                               : None<Scalar>();
        const auto gaps = row || column ? gap_extent(style.gap, children.len()) : 0;
        const bool intrinsic_main = (row || column) && intrinsic && !main_limit;
        Scalar largest_weight {}, unit_size {};
        bool pending {};
        auto measure_child = [&](UiId child, const Node *item, LayoutConstraints limits, Scalar weight = 0) -> Option<UiError> {
            Size size;
            if (intrinsic || Draft) {
                auto probed = Draft ? draft->measure(child, limits, mode) : measure_intrinsic(child, limits, mode);
                if (probed.is_err())
                    return Some(probed.unwrap_err());
                size = probed.unwrap();
            } else {
                auto error = measure(child, limits);
                if (error.is_some()) {
                    if (*error == UiError::LayoutPending) {
                        pending = true;
                        return None();
                    }
                    return error;
                }
                size = item->desired;
            }
            if (intrinsic_main && weight > 0) {
                // One unit must satisfy the most demanding child at its assigned proportion.
                auto &main = row ? size.width : size.height;
                const auto fraction = weight / largest_weight;
                unit_size = maximum(unit_size, fraction > 0 ? main / fraction : main / weight * largest_weight);
                main = 0;
            }
            if (row) {
                desired.width += size.width;
                desired.height = maximum(desired.height, size.height);
            } else if (column) {
                desired.height += size.height;
                desired.width = maximum(desired.width, size.width);
            } else {
                desired.width = maximum(desired.width, size.width);
                desired.height = maximum(desired.height, size.height);
            }
            return None();
        };
        struct WeightedChild {
            UiId id;
            Scalar weight;
            bool fill;
        };
        detail::DocumentVector<WeightedChild> weighted { detail::document_allocator() };
        const LayoutConstraints child_limits { inner.max_width, inner.max_height };
        for (auto child : children) {
            const auto *item = resolve(child);
            if (main_limit || intrinsic_main) {
                const auto *data = Draft ? draft->parent_data(child, item) : &item->parent_data;
                const auto *override_weight = data ? data->get(row ? row_child_weight : column_child_weight) : nullptr;
                const auto &layout = Draft ? draft->base_style(child, item).layout : item->style.layout;
                const auto weight = override_weight ? *override_weight : layout.weight;
                if (weight > 0) {
                    const auto *fill = override_weight ? data->get(row ? row_child_weight_fill : column_child_weight_fill) : nullptr;
                    weighted.push({ child, weight, override_weight ? !fill || *fill : layout.weight_fill });
                    largest_weight = maximum(largest_weight, weight);
                    continue;
                }
            }
            if (auto error = measure_child(child, item, child_limits))
                return Err(*error);
        }
        if (pending)
            return Err(UiError::LayoutPending);
        if (!weighted.is_empty()) {
            // Normalize before summing so even very large finite weights can share space.
            Scalar total {};
            for (const auto &child : weighted)
                total += child.weight / largest_weight;
            auto &main = row ? desired.width : desired.height;
            const auto remaining = main_limit ? maximum(0, *main_limit - main - gaps) : 0;
            Scalar cumulative {}, previous_end {};
            for (const auto &child : weighted) {
                if (intrinsic_main) {
                    if (auto error = measure_child(child.id, nullptr, child_limits, child.weight))
                        return Err(*error);
                    continue;
                }
                cumulative += child.weight / largest_weight;
                const auto end = remaining * (cumulative / total);
                const auto share = end - previous_end;
                previous_end = end;
                auto limits = child_limits;
                if (row) {
                    limits.min_width = child.fill ? share : 0;
                    limits.max_width = Some<Scalar>(share);
                } else {
                    limits.min_height = child.fill ? share : 0;
                    limits.max_height = Some<Scalar>(share);
                }
                if (auto error = measure_child(child.id, Draft ? nullptr : resolve(child.id), limits))
                    return Err(*error);
            }
            if (pending)
                return Err(UiError::LayoutPending);
            if (intrinsic_main)
                main += unit_size * total;
        }
        if (row)
            desired.width += gaps;
        if (column)
            desired.height += gaps;
    }
    if (!desired.valid())
        return fail(LayoutIssue::Strategy, "invalid_size"_str, UiError::InvalidValue);
    const Size constrained { bounded(desired.width, inner.min_width, inner.max_width),
                             bounded(desired.height, inner.min_height, inner.max_height) };
    if (!intrinsic && !Draft)
        node->modifier_content_desired = constrained;
    const auto count = Draft ? draft->modifier_count(id, node) : node->modifiers.len();
    return Ok(count == usize() ? desired : constrained);
}

auto UiDocument::premeasure_detached(UiId id, LayoutConstraints constraints) -> Result<Size, UiError> {
    if (!can_route() || phase_transaction_)
        return Err(UiError::Routing);
    auto root = resolve(id);
    if (!root)
        return Err(UiError::InvalidId);
    if (root->parent || root_ == Some(id) || !constraints.valid())
        return Err(UiError::InvalidValue);
    detail::DocumentVector<UiId> nodes { detail::document_allocator() };
    nodes.push(UiId(id));
    for (usize i {}; i < nodes.len(); ++i) {
        const auto &node = *resolve(nodes[i]);
        if ((node.kind == LayoutKind::Custom && !node.layout_strategy) || node.scene || !node.subcomposition.expired())
            return Err(UiError::InvalidValue);
        if (nodes.len() + node.children.len() > usize(128))
            return Err(UiError::Limit);
        for (auto child : node.children)
            nodes.push(UiId(child));
    }
    const auto diagnostics = layout_diagnostics_.failure_count();
    const auto old_stats = stats_;
    const auto work = layout_work_;
    detail::DocumentVector<UiPhaseDiagnostic> phase_diagnostics { detail::document_allocator() };
    DocumentPhaseTransaction phase_transaction(phase_diagnostics);
    phase_transaction_ = &phase_transaction;
    layout_work_ = 0;
    layout_active_ = true;
    auto error = measure(id, constraints);
    phase_transaction_ = nullptr;
    layout_active_ = false;
    layout_work_ = work;
    stats_ = old_stats;
    layout_diagnostics_.restore_failures(diagnostics);
    if (!phase_transaction.candidates.is_empty()) {
        const auto dirty = layout_dirty_;
        discard_phase_reads(phase_transaction);
        layout_dirty_ = dirty;
        if (!dirty && collect_trace_)
            (**collect_trace_).pending_ = {};
        return Err(error ? *error : UiError::InvalidValue);
    }
    if (error)
        return Err(*error);
    for (auto node : nodes)
        resolve(node)->premeasured = true;
    return Ok(Size(root->desired));
}

auto UiDocument::measure(UiId id, LayoutConstraints available) -> Option<UiError> {
    if (++layout_work_ > 1'000'000)
        return layout_failure({ id, LayoutIssue::Limit, "measure"_str, "work_limit"_str }, UiError::Limit);
    auto &node = *resolve(id);
    if (!node.measure_dirty && node.measure_constraints == Some(available) &&
        (!node.subtree_reads_padding || node.measure_padding == measure_padding_)) {
        ++stats_.measure_cache_hits;
    } else {
        node.measure_dirty = true;
        node.arrange_dirty = true;
        node.subtree_reads_padding = false;
        node.modifier_fixed_width = node.modifier_fixed_height = false;
        auto observation = observe_phase(id, UiPhase::Measure);
        ++stats_.measurements;
        auto measured = measure_node(id, available, MeasureMode::Normal);
        if (measured.is_err())
            return Some(measured.unwrap_err());
        if (auto error = observation.finish())
            return error;
        node.desired = measured.unwrap();
        node.measure_constraints = Some(available);
        node.measure_dirty = false;
    }
    node.measure_padding = measure_padding_;
    // A cache hit can contribute a dependency to a newly measured or reparented ancestor.
    if (node.subtree_reads_padding) {
        auto parent = node.parent;
        while (parent) {
            auto &ancestor = *resolve(*parent);
            if (ancestor.subtree_reads_padding)
                break;
            ancestor.subtree_reads_padding = true;
            parent = ancestor.parent;
        }
    }
    return None();
}

auto UiDocument::measure_intrinsic(UiId id, LayoutConstraints available, MeasureMode mode) -> Result<Size, UiError> {
    if (++layout_work_ > 1'000'000)
        return Err(UiError::Limit);
    auto &node = *resolve(id);
    if (node.intrinsic_size && (*node.intrinsic_size)->mode == mode && (*node.intrinsic_size)->constraints == available &&
        (*node.intrinsic_size)->padding == measure_padding_) {
        ++stats_.measure_cache_hits;
        return Ok(Size((*node.intrinsic_size)->size));
    }
    // An enclosing subtree may already have answered the width query from its cache.
    if (mode == MeasureMode::MaxHeight && node.intrinsic_size && (*node.intrinsic_size)->mode == MeasureMode::MaxWidth) {
        const auto &prior = node.phase_observations[static_cast<unsigned>(UiPhase::IntrinsicMeasure)];
        if (prior)
            phase_transaction_->stage(prior.clone(), true);
    }
    auto observation = observe_phase(id, UiPhase::IntrinsicMeasure);
    ++stats_.measurements;
    auto measured = measure_node(id, available, mode);
    if (measured.is_err())
        return measured;
    if (auto error = observation.finish())
        return Err(*error);
    DocumentIntrinsicSize cache { mode, available, *measured, measure_padding_ };
    if (node.intrinsic_size)
        **node.intrinsic_size = rstd::move(cache);
    else
        node.intrinsic_size = Some(detail::document_box<DocumentIntrinsicSize>(rstd::move(cache)));
    return measured;
}

auto UiDocument::measure_node(UiId id, LayoutConstraints available, MeasureMode mode) -> Result<Size, UiError> {
    return measure_node_impl<false>(id, available, mode, nullptr);
}

template <bool Draft>
auto UiDocument::measure_node_impl(UiId id, LayoutConstraints available, MeasureMode mode, MeasureDraft *draft)
    -> Result<Size, UiError> {
    const bool intrinsic = mode != MeasureMode::Normal;
    auto *node = resolve(id);
    if constexpr (Draft)
        if (!draft->preview) {
            const auto *entry = draft->entry(id);
            if (!node && !entry)
                return Err(UiError::InvalidId);
            const auto kind = entry ? entry->kind : node->kind;
            if (kind == LayoutKind::Viewport || kind == LayoutKind::Custom || kind == LayoutKind::Scene ||
                (entry && (entry->layout_changed || (kind == LayoutKind::Item && !entry->children.is_empty()))) ||
                (!entry && kind == LayoutKind::Item && !node->children.is_empty()) ||
                (node && (!node->modifiers.is_empty() || node->layout_strategy || !node->subcomposition.expired())))
                return Err(UiError::InvalidValue);
        }
    const auto style = (Draft ? draft->style(id, node) : effective_style(*node)).layout;
    auto max_width = intersection(style.max_width, available.max_width);
    auto max_height = intersection(style.max_height, available.max_height);
    auto min_width = maximum(style.min_width, available.min_width);
    auto min_height = maximum(style.min_height, available.min_height);
    if (!intrinsic && !Draft) {
        const bool conflict =
            (available.max_width.is_some() &&
             (min_width > *available.max_width || (style.width.is_some() && *style.width > *available.max_width))) ||
            (available.max_height.is_some() &&
             (min_height > *available.max_height || (style.height.is_some() && *style.height > *available.max_height))) ||
            (style.max_width.is_some() && *style.max_width < available.min_width) ||
            (style.max_height.is_some() && *style.max_height < available.min_height);
        if (rstd::exchange(node->constraint_conflict, conflict) != conflict)
            invalidate_input(id);
    }
    // Parent constraints take precedence over a child's preferred range.
    if (max_width.is_some())
        max_width = Some(maximum(*max_width, available.min_width));
    if (max_height.is_some())
        max_height = Some(maximum(*max_height, available.min_height));
    min_width = constrain(min_width, max_width);
    min_height = constrain(min_height, max_height);
    auto width = style.width ? Some(bounded(*style.width, min_width, max_width)) : max_width;
    auto height = style.height ? Some(bounded(*style.height, min_height, max_height)) : max_height;
    const auto padding = 2 * style.padding;
    LayoutConstraints inner { inset(width, style.padding), inset(height, style.padding), maximum(0, (style.width ? *width : min_width) - padding), maximum(0, (style.height ? *height : min_height) - padding) };
    auto measure_inner = [&](LayoutConstraints limits, MeasureMode pass) {
        if constexpr (Draft)
            return draft->measure_modifier(id, usize(), limits, pass);
        if (!intrinsic && pass != MeasureMode::Normal)
            node->subtree_reads_padding = true;
        return measure_modifier(id, usize(), limits, pass);
    };
    // A single-axis query needs only that contribution, even when the node has its own cap.
    const bool prefer_width = !style.width && style.intrinsic_width == IntrinsicSize::Max;
    const bool prefer_height = !style.height && style.intrinsic_height == IntrinsicSize::Max;
    const bool size_width = prefer_width && mode != MeasureMode::MaxWidth;
    const bool size_height = prefer_height && mode != MeasureMode::MaxWidth && mode != MeasureMode::MaxHeight;
    if (prefer_width && width != Some(min_width)) {
        inner.min_width = 0;
        inner.max_width = None();
        if (size_width) {
            auto natural = measure_inner(inner, MeasureMode::MaxWidth);
            if (!natural)
                return natural;
            width = Some(bounded(natural->width + padding, min_width, max_width));
            inner.min_width = maximum(0, *width - padding);
            inner.max_width = Some(inner.min_width);
        }
    }
    if (prefer_height && mode != MeasureMode::MaxWidth && height != Some(min_height)) {
        inner.min_height = 0;
        inner.max_height = None();
        if (size_height) {
            auto natural = measure_inner(inner, MeasureMode::MaxHeight);
            if (!natural)
                return natural;
            height = Some(bounded(natural->height + padding, min_height, max_height));
            inner.min_height = maximum(0, *height - padding);
            inner.max_height = Some(inner.min_height);
        }
    }
    auto content = measure_inner(inner, mode);
    if (content.is_err()) {
        if (!intrinsic && !Draft && content.unwrap_err() != UiError::LayoutPending && !node->modifiers.is_empty() &&
            !layout_diagnostics_.last_failure_on(id))
            layout_failure({ id, LayoutIssue::Strategy, "measure_modifier"_str, "content_error"_str }, content.unwrap_err());
        return content;
    }
    auto desired = content.unwrap();
    desired.width += 2 * style.padding;
    desired.height += 2 * style.padding;
    if (!desired.valid()) {
        if (!intrinsic && !Draft)
            layout_failure({ id, LayoutIssue::Strategy, "measure"_str, "invalid_padded_size"_str }, UiError::InvalidValue);
        return Err(UiError::InvalidValue);
    }
    return Ok(Size { style.width || size_width ? *width : bounded(desired.width, min_width, max_width),
                     style.height || size_height ? *height : bounded(desired.height, min_height, max_height) });
}

auto UiDocument::arrange_content(UiId id, Size inner, Scalar padding, Transform mapping) -> Option<UiError> {
    auto &node = *resolve(id);
    if (node.modifier_content_transform != mapping) {
        // A modifier can fail after placing content. Keep the children's invalidations for the retry.
        for (auto child : node.children)
            invalidate_input(child);
        node.modifier_content_transform = mapping;
        node.paint_dirty = true;
    }
    if (node.modifier_content_size != inner) {
        node.modifier_content_size = inner;
        node.paint_dirty = true;
    }
    const auto style = effective_style(node).layout;
    if (node.layout_strategy.is_some()) {
        ArrangeContext context(*this, node, id, padding);
        auto result = (*node.layout_strategy)->arrange(context, inner);
        if (context.error.is_some())
            return context.error;
        if (result.is_err())
            return layout_failure({ id, LayoutIssue::Strategy, "arrange"_str, "strategy_error"_str }, result.unwrap_err());
        if (auto index = context.missing_child())
            return layout_failure({ id, LayoutIssue::MissingChild, "arrange"_str, "unplaced"_str, index });
        if (!context.text_links)
            node.layout_text_links = None();
        else if (node.layout_text_links)
            **node.layout_text_links = rstd::move(context.text_links).unwrap();
        else
            node.layout_text_links = Some(detail::document_box<DocumentLayoutTextLinks>(rstd::move(context.text_links).unwrap()));
    } else {
        const bool row = node.kind == LayoutKind::Row;
        const bool column = node.kind == LayoutKind::Column;
        LinearPlacement placement;
        if (row || column) {
            const auto count = node.children.len();
            if (count > usize() && style.linear.arrangement != MainAxisArrangement::Start) {
                auto occupied = gap_extent(style.gap, count);
                for (auto child : node.children) {
                    const auto size = resolve(child)->desired;
                    occupied += row ? size.width : size.height;
                }
                const auto space = maximum(0, (row ? inner.width : inner.height) - occupied);
                placement = distribute_space(style.linear.arrangement, space, count);
            }
        }
        auto offset = placement.offset;
        const auto gap = style.gap + placement.extra_gap;
        for (auto child : node.children) {
            auto &item = *resolve(child);
            Rect child_slot { padding, padding, inner.width, inner.height };
            if (row) {
                child_slot.x += offset;
                child_slot.width = item.desired.width;
                offset += item.desired.width + gap;
            }
            if (column) {
                child_slot.y += offset;
                child_slot.height = item.desired.height;
                offset += item.desired.height + gap;
            }
            if (node.viewport.is_some()) {
                if ((*node.viewport)->axes.horizontal)
                    child_slot.width = maximum(child_slot.width, item.desired.width);
                if ((*node.viewport)->axes.vertical)
                    child_slot.height = maximum(child_slot.height, item.desired.height);
            }
            Option<DocumentCrossAlignment> cross_alignment;
            if (row || column) {
                const auto *alignment = item.parent_data.get(row ? row_child_alignment : column_child_alignment);
                auto cross = alignment ? Some(Alignment(*alignment)) : style.linear.cross_axis_alignment;
                if (cross)
                    cross_alignment = Some(row ? DocumentCrossAlignment { {}, cross } : DocumentCrossAlignment { cross, {} });
            } else if (node.kind == LayoutKind::Stack) {
                if (const auto *alignment = item.parent_data.get(stack_child_alignment))
                    cross_alignment = Some(DocumentCrossAlignment { Some(Alignment(alignment->horizontal)), Some(Alignment(alignment->vertical)) });
            }
            auto error = arrange(child, child_slot, {}, cross_alignment);
            if (error.is_some())
                return error;
        }
        node.layout_text_links = None();
    }
    if (node.viewport.is_some()) {
        auto &view = **node.viewport;
        view.metrics.viewport = inner;
        view.metrics.extent = node.children.is_empty() ? Size {} : resolve(node.children[usize()])->measured;
        view.metrics.maximum = { view.axes.horizontal ? maximum(view.metrics.extent.width - inner.width, 0) : 0,
                                 view.axes.vertical ? maximum(view.metrics.extent.height - inner.height, 0) : 0 };
        clamp_viewport(view);
    }
    return None();
}

auto UiDocument::arrange(UiId id, Rect slot, Option<LayoutPlacement> mapped,
                         Option<DocumentCrossAlignment> cross_alignment) -> Option<UiError> {
    if (++layout_work_ > 1'000'000)
        return layout_failure({ id, LayoutIssue::Limit, "arrange"_str, "work_limit"_str }, UiError::Limit);
    if (!slot.valid())
        return layout_failure({ id, LayoutIssue::Strategy, "arrange"_str, "invalid_slot"_str }, UiError::InvalidValue);
    auto &node = *resolve(id);
    if (!node.arrange_dirty && !node.subtree_arrange_dirty && node.arranged_slot == Some(slot) &&
        node.arranged_cross_alignment == cross_alignment &&
        node.layout_mapping == (mapped.is_some() ? mapped->local_to_slot : Transform {}) &&
        node.layout_local_size == (mapped.is_some() ? Some(mapped->local_size) : None<Size>())) {
        ++stats_.arrange_cache_hits;
        return None();
    }
    auto allocated = slot;
    invalidate_input(id);
    auto observation = observe_phase(id, UiPhase::Placement);
    auto mapping = mapped.is_some() ? mapped->local_to_slot : Transform {};
    auto local_size = mapped.is_some() ? Some(mapped->local_size) : None<Size>();
    if (mapped.is_some()) {
        slot.width = mapped->local_size.width;
        slot.height = mapped->local_size.height;
    }
    node.layout_mapping = mapping;
    node.layout_local_size = local_size;
    auto style = effective_style(node).layout;
    if (cross_alignment) {
        if (cross_alignment->horizontal)
            style.horizontal = *cross_alignment->horizontal;
        if (cross_alignment->vertical)
            style.vertical = *cross_alignment->vertical;
    }
    const auto sizing = node.viewport ? (*node.viewport)->options : ViewportLayoutOptions {};
    auto horizontal_stretch = style.horizontal == Alignment::Stretch && style.width.is_none() &&
                              style.intrinsic_width == IntrinsicSize::Auto && !node.modifier_fixed_width && !sizing.fit_width;
    auto vertical_stretch = style.vertical == Alignment::Stretch && style.height.is_none() &&
                            style.intrinsic_height == IntrinsicSize::Auto && !node.modifier_fixed_height && !sizing.fit_height;
    const auto previous = *node.measure_constraints;
    auto min_width = maximum(style.min_width, previous.min_width);
    auto min_height = maximum(style.min_height, previous.min_height);
    auto max_width = style.max_width.is_some() ? Some(maximum(*style.max_width, previous.min_width)) : None<Scalar>();
    auto max_height =
        style.max_height.is_some() ? Some(maximum(*style.max_height, previous.min_height)) : None<Scalar>();
    max_width = intersection(max_width, Some(slot.width));
    max_height = intersection(max_height, Some(slot.height));
    auto width = bounded(horizontal_stretch ? slot.width : node.desired.width, min_width, max_width);
    auto height = bounded(vertical_stretch ? slot.height : node.desired.height, min_height, max_height);
    if (node.desired.width > width || node.desired.height > height ||
        (horizontal_stretch && node.desired.width != width) || (vertical_stretch && node.desired.height != height)) {
        DocumentPaddingScope scope(measure_padding_, node.measure_padding);
        auto error = measure(id,
                             { Some(width), max_height, constrain(previous.min_width, Some(width)), constrain(previous.min_height, max_height) });
        if (error.is_some())
            return error;
        if (!horizontal_stretch)
            width = constrain(node.desired.width, Some(width));
        if (!vertical_stretch)
            height = bounded(node.desired.height, min_height, max_height);
    }
    ++stats_.arrangements;
    Size measured { width, height };
    bool visit_children = node.arrange_dirty || node.subtree_arrange_dirty || node.measured != measured;
    if (node.measured != measured)
        node.paint_dirty = true;
    node.measured = measured;
    node.position = aligned_position({ slot.x, slot.y }, { slot.width, slot.height }, measured, style);
    Size inner { limit(width - 2 * style.padding, width), limit(height - 2 * style.padding, height) };
    if (visit_children) {
        node.layout_clip = {};
        node.layout_clip_transform = {};
        node.layout_has_text_input_area = false;
        node.layout_text_input_area = None();
    }
    if (visit_children) {
        auto error =
            node.modifiers.is_empty()
                ? arrange_content(id, inner, style.padding)
                : arrange_modifier(id, usize(), inner, Transform { 1, 0, 0, 1, style.padding, style.padding });
        if (error.is_some()) {
            if (*error != UiError::LayoutPending && !node.modifiers.is_empty())
                return layout_failure({ id, LayoutIssue::Strategy, "arrange_modifier"_str, "content_error"_str }, *error);
            return error;
        }
    }
    if (auto error = observation.finish(visit_children); error.is_some())
        return error;
    node.arranged_slot = Some(allocated);
    node.arranged_cross_alignment = cross_alignment;
    node.arrange_dirty = false;
    node.subtree_arrange_dirty = false;
    return None();
}

auto UiDocument::set_layout_strategy(UiId id, Box<LayoutStrategy> strategy) -> Result<empty, UiError> {
    struct Adapter {
        Box<LayoutStrategy> strategy;
        auto measure(LayoutMeasureContext &context, LayoutConstraints c) -> Result<Size, UiError> {
            return strategy->measure(context, c);
        }
        auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
            return strategy->arrange(context, size);
        }
    };
    return install_layout(id, Adapter { rstd::move(strategy) });
}

auto UiDocument::invalidate_layout(UiId id) -> Result<empty, UiError> {
    if ((layout_active_ || painting_ || evaluating_ || editing_))
        return Err(UiError::Routing);
    if (!resolve(id))
        return Err(UiError::InvalidId);
    changed(true, Some(id));
    return Ok(empty {});
}

auto UiDocument::set_viewport_axes(UiId id, ScrollAxes axes) -> Result<empty, UiError> {
    return set_viewport_layout(id, axes);
}

auto UiDocument::set_viewport_layout(UiId id, ScrollAxes axes, Option<ViewportLayoutOptions> options)
    -> Result<empty, UiError> {
    if ((layout_active_ || painting_ || evaluating_ || editing_))
        return Err(UiError::Routing);
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    if (node->viewport.is_none())
        return Err(UiError::InvalidValue);
    auto &view = **node->viewport;
    const auto layout = options.unwrap_or(view.options);
    if (view.axes == axes && view.options == layout)
        return Ok(empty {});
    view.axes = axes;
    view.options = layout;
    changed(true, Some(id));
    return Ok(empty {});
}

auto UiDocument::set_viewport_requires_bounds(UiId id, bool required) -> Result<empty, UiError> {
    if (layout_active_ || painting_ || evaluating_ || editing_)
        return Err(UiError::Routing);
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    if (!node->viewport)
        return Err(UiError::InvalidValue);
    auto &viewport = **node->viewport;
    if (viewport.requires_bounds != required) {
        viewport.requires_bounds = required;
        changed(true, Some(id));
    }
    return Ok(empty {});
}

auto UiDocument::set_viewport_boundary(UiId id, ViewportBoundary boundary) -> Result<empty, UiError> {
    if (layout_active_ || painting_ || evaluating_ || editing_)
        return Err(UiError::Routing);
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    if (node->viewport.is_none() || (boundary != ViewportBoundary::Clamped && boundary != ViewportBoundary::Unclamped))
        return Err(UiError::InvalidValue);
    auto &view = **node->viewport;
    if (view.metrics.boundary != boundary) {
        view.metrics.boundary = boundary;
        if (!layout_dirty_ && mounted(id))
            clamp_viewport(view);
        changed(false, Some(id));
    }
    return Ok(empty {});
}

auto UiDocument::set_viewport_offset(UiId id, Point offset) -> Result<empty, UiError> {
    if ((layout_active_ || painting_ || evaluating_ || editing_))
        return Err(UiError::Routing);
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    if (property_occupied(*node, PresentationProperty::ViewportOffset))
        return Err(UiError::PropertyOwned);
    if (node->viewport.is_none() || !finite(offset.x) || !finite(offset.y))
        return Err(UiError::InvalidValue);
    auto &view = **node->viewport;
    if (!layout_dirty_ && mounted(id))
        offset = viewport_offset(view, offset);
    if (view.requested != offset) {
        view.requested = offset;
        if (!layout_dirty_ && mounted(id))
            clamp_viewport(view);
        else {
            dirty_arrange(id);
            mark_layout_dirty(Some(id));
        }
        changed(false, Some(id));
    }
    return Ok(empty {});
}

auto UiDocument::viewport_metrics(UiId id) -> Result<ViewportMetrics, UiError> {
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    if (node->viewport.is_none())
        return Err(UiError::InvalidValue);
    if (layout_dirty_ || !mounted(id))
        return Err(UiError::LayoutPending);
    return Ok(ViewportMetrics((*node->viewport)->metrics));
}

auto UiDocument::viewport_content(UiId id) -> Result<Option<UiId>, UiError> {
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    if (node->viewport.is_none())
        return Err(UiError::InvalidValue);
    return Ok(node->children.is_empty() ? None<UiId>() : Some(UiId(node->children[usize()])));
}
} // namespace vui
