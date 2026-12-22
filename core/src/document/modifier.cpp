module vui;
import :document.interface;
import :document.memory;
using namespace rstd::prelude;

namespace vui {
struct UiDocument::ModifierMeasure final : DocumentModifierMeasure {
    UiDocument &document;
    UiId id;
    usize index;
    sizing::SizeLimits limits;
    ModifierMeasure(UiDocument &owner, UiId target, usize position, MeasureMode pass)
        : DocumentModifierMeasure(owner.measure_padding_, pass), document(owner), id(target), index(position) {}
    auto node_id() const -> UiId override { return id; }
    auto role() const -> NodeStateKey override { return document.resolve(id)->modifiers[index].role; }
    auto measuring_intrinsics() const -> bool override { return mode != MeasureMode::Normal; }
    auto boundary() -> LayoutBoundary * {
        auto *sample = document.inspection_ && mode == MeasureMode::Normal ? document.inspection_->current : nullptr;
        return sample && index < sample->modifiers.len() ? &sample->modifiers[index] : nullptr;
    }
    auto size_limits() -> sizing::SizeLimits * override {
        return boundary() ? &limits : nullptr;
    }
    auto next_modifier(LayoutConstraints constraints, MeasureMode pass) -> Result<Size, UiError> override {
        const bool query = mode == MeasureMode::Normal && pass != MeasureMode::Normal;
        if (query)
            document.layout_diagnostics_.start_request();
        if (pass == MeasureMode::Normal) {
            if (auto *entry = boundary())
                entry->content = constraints;
        }
        auto result = document.measure_modifier(id, index + usize(1), constraints, pass);
        if (query)
            document.note_query(id, pass, constraints, result, None(), Some(index));
        if (result && pass == MeasureMode::Normal)
            document.resolve(id)->modifiers[index].content_desired = *result;
        return result;
    }
};

auto UiDocument::measure_modifier(UiId id, usize index, LayoutConstraints constraints, MeasureMode mode)
    -> Result<Size, UiError> {
    auto &node = *resolve(id);
    if (index == node.modifiers.len())
        return measure_frame(id, constraints, mode);
    auto &entry = node.modifiers[index];
    if (!entry.binding.alive())
        return Err(UiError::Cancelled);
    ModifierMeasure context(*this, id, index, mode);
    if (mode == MeasureMode::Normal && inspection_ && inspection_->current)
        inspection_->current->append(inspection_->current->modifiers, LayoutBoundary { constraints });
    auto result = measure_modifier_step(context, constraints, [&](auto &next, auto limits) {
        return entry.receiver->layout() ? entry.receiver->measure(next, limits) : next.measure_content(limits);
    });
    if (result.is_err())
        return result;
    auto size = result.unwrap();
    if (mode == MeasureMode::Normal) {
        node.subtree_reads_padding |= context.reads_padding;
        entry.desired = size;
        if (auto *boundary = context.boundary()) {
            boundary->output = size;
            boundary->limits = context.limits;
        }
    }
    return result;
}

struct UiDocument::ModifierArrange final : ModifierArrangeContext {
    UiDocument &document;
    UiId id;
    usize index;
    Transform local_to_node;
    Clip clip;
    bool called {};
    Option<UiError> error;
    ModifierArrange(UiDocument &owner, UiId target, usize position, Transform mapping)
        : document(owner), id(target), index(position), local_to_node(mapping) {}
    auto node_id() const -> UiId override { return id; }
    auto role() const -> NodeStateKey override { return document.resolve(id)->modifiers[index].role; }
    auto desired_content() const -> Size override { return document.resolve(id)->modifiers[index].content_desired; }
    auto clip_content(Clip value) -> Result<empty, UiError> override {
        if (called || !value.valid()) {
            error = Some(UiError::InvalidValue);
            return Err(*error);
        }
        clip = value;
        return Ok(empty {});
    }
    auto place_content(LayoutPlacement placement) -> Result<empty, UiError> override {
        if (called || !placement.valid() || placement.local_size != desired_content() ||
            placement.local_to_slot.inverse().is_none()) {
            error = Some(UiError::InvalidValue);
            return Err(*error);
        }
        called = true;
        auto &node = *document.resolve(id);
        auto &entry = node.modifiers[index];
        if (entry.content_clip != clip) {
            entry.content_clip = clip;
            node.paint_dirty = true;
        }
        entry.content_placement = placement;
        Transform offset { 1, 0, 0, 1, placement.slot.x, placement.slot.y };
        auto mapping = local_to_node * offset * placement.local_to_slot;
        error = document.arrange_modifier(id, index + usize(1), placement.local_size, mapping);
        if (error.is_some())
            return Err(*error);
        return Ok(empty {});
    }
};

auto UiDocument::arrange_modifier(UiId id, usize index, Size size, Transform mapping) -> Option<UiError> {
    auto &node = *resolve(id);
    if (!size.valid() || !mapping.valid() || mapping.inverse().is_none())
        return Some(UiError::InvalidValue);
    if (index == node.modifiers.len()) {
        const auto inset = effective_style(node).layout.padding;
        const auto x = rstd::cmp::min(inset, size.width / 2);
        const auto y = rstd::cmp::min(inset, size.height / 2);
        return arrange_content(id, node.modifier_content_desired, 0, mapping * Transform { 1, 0, 0, 1, x, y });
    }
    auto &entry = node.modifiers[index];
    if (!entry.binding.alive())
        return Some(UiError::Cancelled);
    if (entry.measured != size || entry.local_to_node != mapping)
        node.paint_dirty = true;
    entry.measured = size;
    entry.local_to_node = mapping;
    ModifierArrange context(*this, id, index, mapping);
    auto result = entry.receiver->layout()
                      ? entry.receiver->arrange(context, size)
                      : context.place_content(LayoutPlacement { { 0, 0, size.width, size.height }, size, {} });
    if (context.error.is_some())
        return context.error;
    if (result.is_err())
        return Some(result.unwrap_err());
    return context.called ? None<UiError>() : Some(UiError::MissingChild);
}

struct UiDocument::ModifierDraw final : ModifierDrawContext {
    UiDocument &document;
    UiId id;
    Node &node;
    usize index;
    DisplayListRecorder &recorder;
    Transform mapping;
    bool &repaint;
    PaintContext context;
    bool called {};
    Option<UiError> error;
    ModifierDraw(UiDocument &owner, UiId target, Node &value, usize position, DisplayListRecorder &list,
                 Transform coordinates, bool &dirty)
        : document(owner), id(target), node(value), index(position), recorder(list), mapping(coordinates),
          repaint(dirty), context(
                              target, value.modifiers[position].measured, list,
                              [&] {
                                  auto style = effective_style(value);
                                  style.layout.padding = 0;
                                  return style;
                              }(),
                              coordinates.inverse()) {}
    auto role() const -> NodeStateKey override { return node.modifiers[index].role; }
    auto paint() -> PaintContext & override { return context; }
    auto draw_content() -> Result<empty, UiError> override {
        if (called) {
            error = Some(UiError::InvalidValue);
            return Err(*error);
        }
        called = true;
        auto next = index + usize(1);
        auto coordinates =
            next == node.modifiers.len() ? node.modifier_content_transform : node.modifiers[next].local_to_node;
        auto inverse = mapping.inverse();
        if (inverse.is_none()) {
            error = Some(UiError::InvalidValue);
            return Err(*error);
        }
        recorder.save();
        const auto &clip = node.modifiers[index].content_clip;
        if (clip.enabled)
            recorder.clip(clip.shape);
        recorder.transform(*inverse * coordinates);
        error = document.paint_modifier(id, node, next, recorder, coordinates, repaint);
        recorder.restore();
        if (error.is_some())
            return Err(*error);
        return Ok(empty {});
    }
};

auto UiDocument::paint_modifier(UiId id, Node &node, usize index, DisplayListRecorder &recorder, Transform mapping,
                                bool &repaint) -> Option<UiError> {
    while (index < node.modifiers.len()) {
        const auto &entry = node.modifiers[index];
        if (!entry.binding.alive())
            return Some(UiError::Cancelled);
        if (entry.receiver->drawing() || entry.receiver->layout() || entry.graphics_layer)
            break;
        ++index;
    }
    if (index == node.modifiers.len()) {
        if (mapping != node.modifier_content_transform) {
            auto inverse = mapping.inverse();
            if (!inverse)
                return Some(UiError::InvalidValue);
            recorder.transform(*inverse * node.modifier_content_transform);
        }
        return paint_content(id, node, recorder, repaint);
    }
    auto &entry = node.modifiers[index];
    ModifierDraw context(*this, id, node, index, recorder, mapping, repaint);
    if (entry.graphics_layer)
        recorder.save_graphics_layer(Index(index.to_primitive()));
    auto result = entry.receiver->drawing() ? entry.receiver->draw(context) : context.draw_content();
    if (entry.graphics_layer)
        recorder.restore();
    repaint |= context.context.repaint_requested();
    if (context.error.is_some())
        return context.error;
    return result.is_err() ? Some(result.unwrap_err()) : None<UiError>();
}

auto UiDocument::register_modifier(UiId id, NodeStateKey role, BindingGuard binding, Box<ModifierReceiver> receiver,
                                   bool input_position, bool observe_layout)
    -> Result<empty, UiError> {
    if (!can_route())
        return Err(UiError::Routing);
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    if (!binding.alive())
        return Err(UiError::Cancelled);
    for (const auto &entry : node->modifiers)
        if (entry.binding.alive() && entry.role == role)
            return Err(UiError::InvalidValue);
    bool remeasure = receiver->layout() || effective_style(*node).layout.padding != 0;
    for (usize i {}; i < node->modifiers.len();) {
        auto &entry = node->modifiers[i];
        if (!entry.binding.alive()) {
            remeasure |= entry.receiver->layout();
            node->modifiers.remove(i);
        } else
            ++i;
    }
    track_binding(id, binding);
    node->modifiers.push(DocumentModifier { .role = role, .binding = rstd::move(binding), .receiver = rstd::move(receiver), .desired = node->modifier_content_desired, .content_desired = node->modifier_content_desired, .input_position = input_position, .observe_layout = observe_layout });
    node->paint_dirty = true;
    if (!remeasure) {
        dirty_arrange(id);
        mark_layout_dirty(Some(id), "register_modifier.placement");
    }
    changed(remeasure, Some(id), "register_modifier");
    return Ok(empty {});
}

auto UiDocument::set_modifier_order(UiId id, Vec<NodeStateKey> order) -> Result<empty, UiError> {
    if (!can_route())
        return Err(UiError::Routing);
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    for (usize i {}; i < order.len(); ++i) {
        for (usize j {}; j < i; ++j)
            if (order[i] == order[j])
                return Err(UiError::InvalidValue);
        bool found {};
        for (const auto &entry : node->modifiers)
            found |= entry.role == order[i] && entry.binding.alive();
        if (!found)
            return Err(UiError::InvalidValue);
    }
    usize active {};
    for (const auto &entry : node->modifiers)
        if (entry.binding.alive())
            ++active;
    if (active != order.len())
        return Err(UiError::InvalidValue);
    bool reordered = node->modifiers.len() != order.len();
    if (!reordered)
        for (usize i {}; i < order.len(); ++i)
            reordered |= node->modifiers[i].role != order[i];
    if (!reordered)
        return Ok(empty {});
    detail::DocumentVector<DocumentModifier> entries { detail::document_allocator() };
    for (auto role : order)
        for (usize i {}; i < node->modifiers.len(); ++i)
            if (node->modifiers[i].role == role) {
                auto entry = node->modifiers.remove(i);
                entries.push(rstd::move(entry));
                break;
            }
    node->modifiers = rstd::move(entries);
    node->paint_dirty = true;
    changed(true, Some(id));
    return Ok(empty {});
}

auto UiDocument::invalidate_modifier(UiId id, NodeStateKey role, bool requested_placement) -> Result<empty, UiError> {
    if (!can_route())
        return Err(UiError::Routing);
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    for (const auto &entry : node->modifiers)
        if (entry.role == role && entry.binding.alive()) {
            node->paint_dirty |= entry.receiver->drawing();
            const bool layout = entry.receiver->layout();
            if (requested_placement && !layout)
                return invalidate_placement(id);
            changed(layout, Some(id), "invalidate_modifier", layout && !layout_dirty_ && collect_trace_ ? entry.receiver->diagnostic_type() : "");
            return Ok(empty {});
        }
    return Err(UiError::InvalidValue);
}

auto UiDocument::set_modifier_graphics_layer(UiId id, NodeStateKey role, GraphicsLayerProperties properties)
    -> Result<empty, UiError> {
    if (!can_route())
        return Err(UiError::Routing);
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    if (!properties.valid())
        return Err(UiError::InvalidValue);
    for (auto &entry : node->modifiers) {
        if (entry.role != role || !entry.binding.alive())
            continue;
        if (entry.graphics_layer == Some(properties))
            return Ok(empty {});
        node->paint_dirty |= entry.graphics_layer.is_none();
        entry.graphics_layer = Some(properties);
        changed(false, Some(id));
        return Ok(empty {});
    }
    return Err(UiError::InvalidValue);
}

auto UiDocument::modifier_geometry(UiId id, NodeStateKey role) -> Result<ModifierGeometry, UiError> {
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    if (layout_dirty_ || !mounted(id))
        return Err(UiError::LayoutPending);
    Transform layers;
    for (const auto &entry : node->modifiers) {
        if (entry.role == role && entry.binding.alive())
            return Ok(ModifierGeometry { entry.measured, layers * entry.local_to_node });
        layers = layers * entry.graphics_mapping();
    }
    return Err(UiError::InvalidValue);
}

auto UiDocument::content_geometry(UiId id) -> Result<ModifierGeometry, UiError> {
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    if (layout_dirty_ || !mounted(id))
        return Err(UiError::LayoutPending);
    return Ok(resolved_content_geometry(*node));
}

auto UiDocument::resolved_content_geometry(const Node &node) -> ModifierGeometry {
    if (node.modifiers.is_empty())
        return { node.measured, {} };
    Transform layers;
    for (const auto &entry : node.modifiers)
        layers = layers * entry.graphics_mapping();
    return { node.modifier_content_size, layers * node.modifier_content_transform };
}
}
