module vui;
import :document.interface;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

namespace vui {
auto UiDocument::validate_style(Node &node, const NodeStylePatch &patch) -> Result<NodeStyle, UiError> {
    if (!patch.valid())
        return Err(UiError::InvalidValue);
    auto value = patch.apply(node.style);
    if (!value.valid() || (node.viewport.is_some() && value.clip.enabled))
        return Err(UiError::InvalidValue);
    const auto &old = node.style;
    if (((value.layout.width != old.layout.width || value.layout.intrinsic_width != old.layout.intrinsic_width) &&
         property_occupied(node, PresentationProperty::Width)) ||
        ((value.layout.height != old.layout.height || value.layout.intrinsic_height != old.layout.intrinsic_height) &&
         property_occupied(node, PresentationProperty::Height)) ||
        (value.transform != old.transform && property_occupied(node, PresentationProperty::Transform)) ||
        (value.opacity != old.opacity && property_occupied(node, PresentationProperty::Opacity)) ||
        ((value.background != old.background || value.radius != old.radius) &&
         property_occupied(node, PresentationProperty::Background)) ||
        (value.clip != old.clip && property_occupied(node, PresentationProperty::Clip)) ||
        (value.content_tint != old.content_tint && property_occupied(node, PresentationProperty::ContentTint)) ||
        (value.paint_color != old.paint_color && property_occupied(node, PresentationProperty::PaintColor)) ||
        (value.visible != old.visible &&
         (property_occupied(node, PresentationProperty::Visible) || value_occupied(node, UiValueProperty::Visible))))
        return Err(UiError::PropertyOwned);
    return Ok(rstd::move(value));
}

void UiDocument::input_style_changed(UiId id, const NodeStyle &before, const NodeStyle &after) {
    if (before.visible != after.visible || before.enabled != after.enabled ||
        before.hit_test_visible != after.hit_test_visible ||
        (before.transform != after.transform && before.transform.is_invertible() != after.transform.is_invertible()))
        invalidate_input_eligibility(id);
}

void UiDocument::style_changed(UiId id, Node &node, const NodeStyle &base) {
    if (base == node.style)
        return;
    auto before = effective_style(node, base);
    auto after = effective_style(node);
    input_style_changed(id, before, after);
    if (before.z_index != after.z_index) {
        if (node.parent) {
            invalidate_input(*node.parent);
            stacking_changes_.insert(node.parent->slot);
        }
        before.z_index = after.z_index;
    }
    if (before == after) {
        changed(false, Some(id));
        return;
    }
    if (before.background != after.background || before.radius != after.radius ||
        before.layout.padding != after.layout.padding)
        node.paint_dirty = true;
    if (before.layout != after.layout) {
        auto dimensions = before.layout;
        dimensions.horizontal = after.layout.horizontal;
        dimensions.vertical = after.layout.vertical;
        dimensions.linear = after.layout.linear;
        const auto stretch = Some(Alignment::Stretch);
        if (dimensions == after.layout && before.layout.horizontal != Alignment::Stretch &&
            after.layout.horizontal != Alignment::Stretch && before.layout.vertical != Alignment::Stretch &&
            after.layout.vertical != Alignment::Stretch &&
            (before.layout.linear.cross_axis_alignment == stretch) ==
                (after.layout.linear.cross_axis_alignment == stretch)) {
            dirty_arrange(id);
            mark_layout_dirty(Some(id), "style_changed.arrange");
            changed(false, Some(id));
        } else
            changed(true, Some(id));
    } else
        changed(false, Some(id));
}

auto UiDocument::base_style(UiId id) -> Result<NodeStyle, UiError> {
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    return Ok(NodeStyle(node->style));
}

auto UiDocument::resolved_style(UiId id) -> Result<NodeStyle, UiError> {
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    return Ok(effective_style(*node));
}

auto UiDocument::patch_style(UiId id, const NodeStylePatch &patch) -> Result<empty, UiError> {
    if (layout_active_ || painting_ || evaluating_ || editing_)
        return Err(UiError::Routing);
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    auto checked = validate_style(*node, patch);
    if (checked.is_err())
        return Err(checked.unwrap_err());
    auto before = node->style;
    node->style = checked.unwrap();
    style_changed(id, *node, before);
    return Ok(empty {});
}

auto UiDocument::set_layout(UiId id, LayoutStyle value) -> Result<empty, UiError> {
    return patch_style(id, NodeStylePatch::layout(rstd::move(value)));
}

auto UiDocument::set_background(UiId id, Color value, Scalar radius) -> Result<empty, UiError> {
    NodeStyle style;
    style.background = value;
    style.radius = radius;
    return patch_style(id, NodeStylePatch::select(style, { NodeStyleField::Background, NodeStyleField::Radius }));
}

auto UiDocument::set_transform(UiId id, Transform value) -> Result<empty, UiError> {
    NodeStyle style;
    style.transform = value;
    return patch_style(id, NodeStylePatch::select(style, { NodeStyleField::Transform }));
}

auto UiDocument::set_opacity(UiId id, Scalar value) -> Result<empty, UiError> {
    NodeStyle style;
    style.opacity = value;
    return patch_style(id, NodeStylePatch::select(style, { NodeStyleField::Opacity }));
}

auto UiDocument::set_z_index(UiId id, Scalar value) -> Result<empty, UiError> {
    NodeStyle style;
    style.z_index = value;
    return patch_style(id, NodeStylePatch::select(style, { NodeStyleField::ZIndex }));
}

auto UiDocument::set_content_tint(UiId id, Color value) -> Result<empty, UiError> {
    NodeStyle style;
    style.content_tint = value;
    return patch_style(id, NodeStylePatch::select(style, { NodeStyleField::ContentTint }));
}

auto UiDocument::set_paint_color(UiId id, Color value) -> Result<empty, UiError> {
    NodeStyle style;
    style.paint_color = value;
    return patch_style(id, NodeStylePatch::select(style, { NodeStyleField::PaintColor }));
}

auto UiDocument::set_clip(UiId id, Clip value) -> Result<empty, UiError> {
    NodeStyle style;
    style.clip = value;
    return patch_style(id, NodeStylePatch::select(style, { NodeStyleField::Clip }));
}

auto UiDocument::set_visible(UiId id, bool value) -> Result<empty, UiError> {
    NodeStyle style;
    style.visible = value;
    return patch_style(id, NodeStylePatch::select(style, { NodeStyleField::Visible }));
}

auto UiDocument::set_hit_self(UiId id, bool value) -> Result<empty, UiError> {
    NodeStyle style;
    style.hit_self = value;
    return patch_style(id, NodeStylePatch::select(style, { NodeStyleField::HitSelf }));
}

auto UiDocument::set_text_input_area(UiId id, Option<Rect> area) -> Result<empty, UiError> {
    NodeStyle style;
    style.text_input_area = area;
    return patch_style(id, NodeStylePatch::select(style, { NodeStyleField::TextInputArea }));
}

auto UiDocument::set_text_input_action(UiId id, TextInputAction action) -> Result<empty, UiError> {
    NodeStyle style;
    style.text_input_action = action;
    return patch_style(id, NodeStylePatch::select(style, { NodeStyleField::TextInputAction }));
}

auto UiDocument::set_interaction(UiId id, bool hit_test_visible, bool enabled, bool focusable)
    -> Result<empty, UiError> {
    NodeStyle style;
    style.hit_test_visible = hit_test_visible;
    style.enabled = enabled;
    style.focusable = focusable;
    return patch_style(id, NodeStylePatch::select(style, { NodeStyleField::HitTestVisible, NodeStyleField::Enabled, NodeStyleField::Focusable }));
}

void UiDocument::revoke_property(Node &node, PresentationProperty property) {
    auto owner = node.property_owner[property_index(property)].upgrade();
    if (owner.is_some())
        owner->get()->active = false;
    node.property_owner[property_index(property)] = {};
}

auto UiDocument::read_property(UiId id, Node &node, PresentationProperty property, bool base) -> PropertyWrite {
    auto style = base ? node.style : effective_style(node);
    PropertyWrite result { { id, property } };
    switch (property) {
    case PresentationProperty::Transform:
        result.value = AnimationValue::Matrix(style.transform);
        break;
    case PresentationProperty::Opacity:
        result.value = AnimationValue::Number(style.opacity);
        break;
    case PresentationProperty::Width:
        result.value = AnimationValue::Number(style.layout.width.is_some() ? *style.layout.width : node.measured.width);
        result.automatic_size = style.layout.width.is_none();
        break;
    case PresentationProperty::Height:
        result.value =
            AnimationValue::Number(style.layout.height.is_some() ? *style.layout.height : node.measured.height);
        result.automatic_size = style.layout.height.is_none();
        break;
    case PresentationProperty::Background:
        result.value = AnimationValue::Tint(style.background);
        break;
    case PresentationProperty::ContentTint:
        result.value = AnimationValue::Tint(style.content_tint);
        break;
    case PresentationProperty::PaintColor:
        result.value = AnimationValue::Tint(style.paint_color);
        break;
    case PresentationProperty::CharacterSpacing:
        result.value = AnimationValue::Number(node.text.is_some() ? (*node.text)->character_spacing : Scalar(0));
        break;
    case PresentationProperty::TextColor:
        result.value = AnimationValue::Tint(node.text.is_some() ? (*node.text)->color : Color {});
        break;
    case PresentationProperty::Visible:
        result.value = AnimationValue::Number(style.visible ? 1 : 0);
        break;
    case PresentationProperty::Count:
        break;
    case PresentationProperty::Clip:
        result.clip = style.clip;
        break;
    case PresentationProperty::ViewportOffset:
        result.point = node.viewport.is_some() ? (*node.viewport)->requested : Point {};
        break;
    }
    return result;
}

auto UiDocument::valid_property(const PropertyWrite &write, const Node &node) const -> bool {
    auto property = write.key.property;
    if (property_index(property) >= static_cast<unsigned>(PresentationProperty::Count))
        return false;
    if (write.automatic_size)
        return property == PresentationProperty::Width || property == PresentationProperty::Height;
    if (property == PresentationProperty::ContentTint || property == PresentationProperty::PaintColor)
        return write.value.is_Tint() && write.value.as_Tint().value.valid();
    if (property == PresentationProperty::CharacterSpacing)
        return node.text.is_some() && write.value.is_Number() && finite(write.value.as_Number().value);
    if (property == PresentationProperty::TextColor)
        return node.text.is_some() && write.value.is_Tint() && write.value.as_Tint().value.valid();
    if (property == PresentationProperty::Visible)
        return write.value.is_Number() && (write.value.as_Number().value == 0 || write.value.as_Number().value == 1);
    if (property == PresentationProperty::Clip)
        return write.clip.valid() && node.viewport.is_none();
    if (property == PresentationProperty::ViewportOffset)
        return node.viewport.is_some() && finite(write.point.x) && finite(write.point.y);
    return write.value.valid(static_cast<AnimationProperty>(property_index(property)));
}

void UiDocument::apply_property(Node &node, const PropertyWrite &write) {
    auto before = effective_style(node);
    auto offset = node.viewport.is_some() ? (*node.viewport)->metrics.offset : Point {};
    switch (write.key.property) {
    case PresentationProperty::Transform:
        node.style.transform = write.value.as_Matrix().value;
        break;
    case PresentationProperty::Opacity:
        node.style.opacity = write.value.as_Number().value;
        break;
    case PresentationProperty::Width:
        node.style.layout.width = write.automatic_size ? None<Scalar>() : Some(Scalar(write.value.as_Number().value));
        break;
    case PresentationProperty::Height:
        node.style.layout.height = write.automatic_size ? None<Scalar>() : Some(Scalar(write.value.as_Number().value));
        break;
    case PresentationProperty::Background:
        node.style.background = write.value.as_Tint().value;
        break;
    case PresentationProperty::ContentTint:
        node.style.content_tint = write.value.as_Tint().value;
        break;
    case PresentationProperty::PaintColor:
        node.style.paint_color = write.value.as_Tint().value;
        break;
    case PresentationProperty::CharacterSpacing:
        write_character_spacing(write.key.target, node, write.value.as_Number().value);
        return;
    case PresentationProperty::TextColor:
        write_text_color(write.key.target, node, write.value.as_Tint().value);
        return;
    case PresentationProperty::Visible:
        write_visible(write.key.target, node, write.value.as_Number().value == 1);
        return;
    case PresentationProperty::Count:
        break;
    case PresentationProperty::Clip:
        node.style.clip = write.clip;
        break;
    case PresentationProperty::ViewportOffset: {
        auto &viewport = **node.viewport;
        viewport.requested = write.point;
        viewport.metrics.offset = viewport_offset(viewport, write.point);
        break;
    }
    }
    auto after = effective_style(node);
    auto next_offset = node.viewport.is_some() ? (*node.viewport)->metrics.offset : Point {};
    input_style_changed(write.key.target, before, after);
    if (before.background != after.background)
        node.paint_dirty = true;
    if (before.transform != after.transform || before.opacity != after.opacity ||
        before.background != after.background || before.clip != after.clip || before.layout != after.layout ||
        before.content_tint != after.content_tint || before.paint_color != after.paint_color || offset != next_offset)
        changed(before.layout != after.layout, Some(UiId(write.key.target)));
}

auto UiDocument::take_over(slice<PropertyKey> keys, TakeoverPolicy policy) -> Result<PresentationLease, UiError> {
    if (layout_active_ || painting_ || evaluating_ || editing_)
        return Err(UiError::Routing);
    if (keys.is_empty() || keys.len() > usize(256) || !lease_owner_.alive())
        return Err(UiError::InvalidValue);
    if (next_lease_ == ~Serial {})
        return Err(UiError::Limit);
    for (usize i {}; i < keys.len(); ++i) {
        auto node = resolve(keys[i].target);
        if (!node || !mounted(keys[i].target))
            return Err(UiError::InvalidId);
        if (property_index(keys[i].property) >= static_cast<unsigned>(PresentationProperty::Count))
            return Err(UiError::InvalidValue);
        if ((keys[i].property == PresentationProperty::TextColor ||
             keys[i].property == PresentationProperty::CharacterSpacing) &&
            node->text.is_none())
            return Err(UiError::InvalidValue);
        if (keys[i].property == PresentationProperty::Visible && value_occupied(*node, UiValueProperty::Visible))
            return Err(UiError::PropertyOwned);
        for (usize j {}; j < i; ++j)
            if (keys[j] == keys[i])
                return Err(UiError::InvalidValue);
        if ((keys[i].property == PresentationProperty::Width || keys[i].property == PresentationProperty::Height) &&
            layout_dirty_)
            return Err(UiError::LayoutPending);
        if (keys[i].property == PresentationProperty::ViewportOffset && node->viewport.is_none())
            return Err(UiError::InvalidValue);
        if (keys[i].property == PresentationProperty::Clip && node->viewport.is_some())
            return Err(UiError::InvalidValue);
        if (policy == TakeoverPolicy::RejectOccupied) {
            if (property_occupied(*node, keys[i].property))
                return Err(UiError::PropertyOwned);
            for (const auto &animation : animations_)
                if (animation.state.target == keys[i].target &&
                    property_index(keys[i].property) == static_cast<unsigned>(animation.state.property))
                    return Err(UiError::PropertyOwned);
        }
    }
    auto state = rstd::rc::make_rc<PropertyLeaseState>();
    auto stored = state.get();
    stored->document = session_;
    stored->id = next_lease_++;
    stored->owner = lease_owner_.guard();
    for (const auto &key : keys) {
        auto &node = *resolve(key.target);
        stored->keys.push(PropertyKey(key));
        stored->mounts.push(Serial(node.mount_generation));
        stored->originals.push(read_property(key.target, node, key.property, true));
        auto current = read_property(key.target, node, key.property);
        stored->current.push(PropertyWrite(current));
        revoke_property(node, key.property);
        for (auto i = animations_.len(); i > usize(); --i) {
            auto &animation = animations_[i - usize(1)];
            if (animation.state.target == key.target &&
                property_index(key.property) == static_cast<unsigned>(animation.state.property))
                end_animation(i - usize(1), AnimationEndReason::Replaced, true);
        }
        apply_property(node, current);
        node.property_owner[property_index(key.property)] = state.downgrade();
    }
    return Ok(PresentationLease(rstd::move(state)));
}

auto UiDocument::write_presentation(PresentationLease &lease, const PresentationBatch &batch,
                                    Option<BindingGuard> driver) -> Result<empty, UiError> {
    if (layout_active_ || painting_ || evaluating_ || editing_)
        return Err(UiError::Routing);
    if (!lease.active() || lease.state_.get()->document != session_)
        return Err(UiError::PropertyOwned);
    if (driver.is_some() && !driver->alive())
        return Err(UiError::PropertyOwned);
    auto state = lease.state_.get();
    if (driver.is_some() && state->driver.is_some() && !driver->same_binding(*state->driver))
        return Err(UiError::PropertyOwned);
    for (usize i {}; i < state->keys.len(); ++i) {
        auto node = resolve(state->keys[i].target);
        if (!node || node->mount_generation != state->mounts[i])
            return Err(UiError::InvalidId);
        auto owner = node->property_owner[property_index(state->keys[i].property)].upgrade();
        if (owner.is_none() || owner->get() != state)
            return Err(UiError::PropertyOwned);
    }
    for (usize i {}; i < batch.writes().len(); ++i) {
        const auto &write = batch.writes()[i];
        auto node = resolve(write.key.target);
        if (!node || !valid_property(write, *node))
            return Err(UiError::InvalidValue);
        bool found {};
        for (const auto &key : state->keys)
            found |= key == write.key;
        if (!found)
            return Err(UiError::PropertyOwned);
        for (usize j {}; j < i; ++j)
            if (batch.writes()[j].key == write.key)
                return Err(UiError::InvalidValue);
    }
    if (driver.is_some())
        state->driver = rstd::move(driver);
    for (const auto &write : batch.writes()) {
        auto &node = *resolve(write.key.target);
        apply_property(node, write);
        for (auto &current : state->current)
            if (current.key == write.key)
                current = write;
    }
    return Ok(empty {});
}

auto UiDocument::set_presentation(const PresentationBatch &batch) -> Result<empty, UiError> {
    if (layout_active_ || painting_ || evaluating_ || editing_)
        return Err(UiError::Routing);
    if (batch.writes().len() > usize(256))
        return Err(UiError::Limit);
    for (usize i {}; i < batch.writes().len(); ++i) {
        const auto &write = batch.writes()[i];
        auto node = resolve(write.key.target);
        if (!node)
            return Err(UiError::InvalidId);
        if (!valid_property(write, *node))
            return Err(UiError::InvalidValue);
        if (property_occupied(*node, write.key.property))
            return Err(UiError::PropertyOwned);
        if (write.key.property == PresentationProperty::Visible && value_occupied(*node, UiValueProperty::Visible))
            return Err(UiError::PropertyOwned);
        for (usize j {}; j < i; ++j)
            if (batch.writes()[j].key == write.key)
                return Err(UiError::InvalidValue);
    }
    for (const auto &write : batch.writes())
        apply_property(*resolve(write.key.target), write);
    return Ok(empty {});
}

auto UiDocument::release_presentation(PresentationLease &lease, LeaseEndPolicy policy) -> Result<empty, UiError> {
    if (layout_active_ || painting_ || evaluating_ || editing_)
        return Err(UiError::Routing);
    if (!lease.active() || lease.state_.get()->document != session_)
        return Err(UiError::PropertyOwned);
    if (policy == LeaseEndPolicy::RestoreBase) {
        for (const auto &write : lease.state_.get()->originals)
            if (!resolve(write.key.target))
                return Err(UiError::InvalidId);
        for (const auto &write : lease.state_.get()->originals)
            apply_property(*resolve(write.key.target), write);
    }
    lease.revoke();
    return Ok(empty {});
}

void UiDocument::notify_targets() {
    Vec<Rc<UiTargetState>> changed_targets;
    for (auto &weak : value_targets_) {
        auto target = weak.upgrade();
        if (target.is_none())
            continue;
        auto &state = *target->get();
        auto node = resolve(state.node);
        UiTargetStatus next { node != nullptr, node && mounted(state.node), node ? node->mount_generation : 0 };
        if (state.status != next) {
            state.status = next;
            changed_targets.push(rstd::move(*target));
        }
    }
    value_targets_.retain([](const auto &weak) {
        return !weak.expired();
    });
    for (auto &target : changed_targets) {
        auto &state = *target.get();
        Vec<Rc<UiTargetObserver>> callbacks;
        for (auto &observer : state.observers)
            if (observer->guard.alive())
                callbacks.push(observer.clone());
        for (auto &observer : callbacks)
            if (observer->guard.alive())
                observer.get()->callback->operator()(state.status);
        state.observers.retain([](const auto &observer) {
            return observer->guard.alive();
        });
    }
}

auto UiDocument::value_occupied(Node &node, UiValueProperty property) -> bool {
    auto writer = node.value_writer[unsigned(property)].upgrade();
    return writer.is_some() && (*writer)->active;
}

auto UiDocument::write_visible(UiId id, Node &node, bool value) -> bool {
    if (node.style.visible == value)
        return false;
    const auto before = node.style;
    node.style.visible = value;
    style_changed(id, node, before);
    return true;
}

auto UiDocument::text_target(UiId id) -> Result<UiPropertyTarget<String>, UiError> {
    return value_target<String>(id, UiValueProperty::Text);
}

auto UiDocument::visible_target(UiId id) -> Result<UiPropertyTarget<bool>, UiError> {
    return value_target<bool>(id, UiValueProperty::Visible);
}

auto UiDocument::image_target(UiId id) -> Result<UiPropertyTarget<Option<ImageData>>, UiError> {
    return value_target<Option<ImageData>>(id, UiValueProperty::Image);
}

auto UiDocument::apply_values(UiValueBatch batch) -> Result<usize, UiValueBatchError> {
    if (layout_active_ || painting_ || evaluating_ || editing_)
        return Err(UiValueBatchError { usize(), UiError::Routing });
    if (batch.size() > usize(4096))
        return Err(UiValueBatchError { usize(), UiError::Limit });
    for (usize i {}; i < batch.entries_.len(); ++i) {
        const auto &entry = batch.entries_[i];
        if (!entry.writer || !entry.writer->active)
            return Err(UiValueBatchError { i, UiError::Cancelled });
        const auto &target = *entry.writer->target;
        auto node = resolve(target.node);
        if (target.document != session_ || !node)
            return Err(UiValueBatchError { i, UiError::InvalidId });
        if (!mounted(target.node) || node->mount_generation != entry.generation)
            return Err(UiValueBatchError { i, UiError::Cancelled });
        auto owner = node->value_writer[unsigned(target.property)].upgrade();
        if (owner.is_none() || owner->get() != entry.writer.get())
            return Err(UiValueBatchError { i, UiError::PropertyOwned });
    }
    usize changed_count {};
    for (auto &entry : batch.entries_) {
        const auto &target = *entry.writer->target;
        auto node = resolve(target.node);
        switch (target.property) {
        case UiValueProperty::Text:
            changed_count += usize(write_text(target.node, *node, rstd::move(entry.text)));
            break;
        case UiValueProperty::Visible:
            changed_count += usize(write_visible(target.node, *node, entry.visible));
            break;
        case UiValueProperty::Image:
            changed_count += usize(write_image(target.node, *node, rstd::move(entry.image)));
            break;
        }
    }
    return Ok(changed_count);
}

void UiDocument::GeometryObservations::unindex(Serial key, GeometryObserver &observer) {
    for (auto id : observer.dependencies) {
        auto entries = by_node.get_mut(NodeKey { id }).unwrap();
        entries->remove(key);
        if (entries->is_empty())
            by_node.remove(NodeKey { id });
    }
    observer.dependencies.clear();
}

void UiDocument::GeometryObservations::index(Serial key, GeometryObserver &observer, const UiUpdate &snapshot) {
    unindex(key, observer);
    const UiId endpoints[] { observer.source, observer.reference };
    for (auto id : endpoints) {
        auto cursor = Some(id);
        while (cursor) {
            NodeKey node { *cursor };
            auto entries = by_node.get_mut(node);
            if (!entries) {
                by_node.insert(node, Subscribers::make_in(detail::document_allocator()));
                entries = by_node.get_mut(node);
            }
            unsigned role = *cursor == id ? Endpoint : Ancestor;
            if (observer.role && id == observer.source)
                role |= *cursor == id ? ModifierEndpoint : ModifierAncestor;
            if (auto previous = (*entries)->get_mut(key)) {
                **previous |= role;
            } else {
                (*entries)->insert(key, role);
                observer.dependencies.push(UiId(*cursor));
            }
            const auto *visual = snapshot.get(*cursor);
            if (!visual)
                break;
            cursor = visual->parent;
        }
    }
}

void UiDocument::GeometryObservations::remove(Serial key) {
    auto removed = observers.remove(key);
    if (removed)
        unindex(key, *removed->get());
    pending.remove(key);
    if (observers.is_empty()) {
        base = None();
        stale = false;
    }
}

void UiDocument::GeometryObservations::invalidate(const UiUpdate &snapshot) {
    if (base) {
        if (auto changes = snapshot.changes_from(*base)) {
            for (auto id : *changes) {
                auto subscribers = by_node.get(NodeKey { id });
                if (!subscribers)
                    continue;
                const auto *before = base->get(id), *now = snapshot.get(id);
                const bool path = !before || !now || before->parent != now->parent;
                unsigned affected {};
                if (path || before->properties.transform != now->properties.transform ||
                    before->properties.visible != now->properties.visible) {
                    affected = Endpoint | Ancestor;
                } else {
                    if (before->mount_generation != now->mount_generation || before->layout_bounds != now->layout_bounds)
                        affected |= Endpoint;
                    if (before->child_space_transform() != now->child_space_transform())
                        affected |= Ancestor;
                    if (before->layer_content_visible != now->layer_content_visible)
                        affected |= Ancestor | ModifierAncestor;
                    const auto &a = before->properties, &b = now->properties;
                    if ((a.opacity == 0) != (b.opacity == 0) || a.clip != b.clip || a.clip_transform != b.clip_transform ||
                        a.layout_clip != b.layout_clip || a.layout_clip_transform != b.layout_clip_transform)
                        affected |= ModifierEndpoint | ModifierAncestor;
                    if (!before->modifier_hit.same_storage(now->modifier_hit)) {
                        affected |= ModifierEndpoint;
                        if (!before->modifier_hit || !now->modifier_hit ||
                            before->modifier_hit->clips.as_slice() != now->modifier_hit->clips.as_slice())
                            affected |= ModifierAncestor;
                    }
                }
                if (!affected)
                    continue;
                auto entries = (*subscribers)->iter();
                while (auto entry = entries.next()) {
                    if (!(affected & *entry->get<1>()))
                        continue;
                    auto key = *entry->get<0>();
                    if (auto queued = pending.get_mut(key))
                        **queued |= path;
                    else
                        pending.insert(key, path);
                }
            }
        } else {
            auto keys = observers.keys();
            while (auto key = keys.next())
                pending.insert(**key, true);
        }
    }
    // All unprocessed observers stay queued if a callback invalidates this publication.
    base = Some(UiUpdate(snapshot));
}

auto UiDocument::dispatch_text_layout_callbacks(const UiUpdate &snapshot) -> Result<empty, UiError> {
    if (text_layout_observers_.is_empty() || !bindings_.open()) {
        text_layout_observers_.clear();
        pending_text_layouts_ = false;
        return Ok(empty {});
    }
    if (!pending_text_layouts_ && observed_text_revision_ == snapshot.revision() &&
        observed_text_layout_revision_ == snapshot.layout_revision())
        return Ok(empty {});
    if (!frame_current(snapshot.revision())) {
        pending_text_layouts_ = true;
        return Ok(empty {});
    }
    observed_text_revision_ = snapshot.revision();
    observed_text_layout_revision_ = snapshot.layout_revision();
    pending_text_layouts_ = false;
    const auto count = text_layout_observers_.len();
    for (usize i {}; i < count; ++i) {
        auto observer = text_layout_observers_[i].clone();
        if (!observer->subscriber.alive())
            continue;
        const auto *visual = snapshot.get(observer->target);
        Option<TextLayout> layout;
        if (visual && visual->properties.visible) {
            auto current = text_layout(observer->target);
            if (current.is_ok())
                layout = Some(rstd::move(current).unwrap());
        }
        auto id = layout ? Some(layout->id()) : None<Serial>();
        const auto mount = visual ? visual->mount_generation : Serial {};
        if (observer->initialized && observer->published == id && observer->mount == mount)
            continue;
        if (observer.get()->changed.emit(layout).is_err())
            return Err(UiError::Routing);
        observer.get()->initialized = true;
        observer.get()->published = id;
        observer.get()->mount = mount;
        if (!frame_current(snapshot.revision())) {
            pending_text_layouts_ = true;
            break;
        }
    }
    text_layout_observers_.retain([&](const auto &observer) {
        return observer->subscriber.alive() && valid(observer->target);
    });
    return Ok(empty {});
}

namespace {
auto observed_geometry(const UiUpdate &snapshot, const DocumentGeometryObserver &observer) -> DocumentGeometryValue {
    if (observer.coordinates && !observer.role) {
        auto *node = snapshot.get(observer.source);
        auto transform = snapshot.local_to_surface(observer.source);
        if (!node || !transform)
            return {};
        auto bounds = node->layout_bounds;
        Size size { bounds.width, bounds.height };
        auto visible = visible_surface_bounds(snapshot, observer.source, bounds, {});
        return { {}, Some(ModifierCoordinates { size, size, {}, *transform, rstd::move(visible), node->mount_generation }) };
    }
    if (!observer.role)
        return { relative_geometry(snapshot, observer.source, observer.reference), {} };
    auto coordinates = modifier_coordinates(snapshot, observer.source, *observer.role);
    if (observer.coordinates)
        return { {}, rstd::move(coordinates) };
    if (!coordinates)
        return {};
    auto relative = relative_geometry(snapshot, observer.source, observer.reference);
    if (relative) {
        relative->bounds = { 0, 0, coordinates->size.width, coordinates->size.height };
        relative->local_to_reference = relative->local_to_reference * coordinates->local_to_node;
        relative->visible = relative->visible && bool(coordinates->visible_bounds);
    }
    return { rstd::move(relative), {} };
}
} // namespace

auto UiDocument::dispatch_geometry_callbacks(const UiUpdate &snapshot) -> Result<empty, UiError> {
    auto scope = acquire_route();
    if (scope.is_err())
        return Err(scope.unwrap_err());
    if (snapshot.document() != session_)
        return Err(UiError::InvalidValue);
    auto text_layouts = dispatch_text_layout_callbacks(snapshot);
    if (text_layouts.is_err())
        return Err(text_layouts.unwrap_err());
    if (geometry_.observers.is_empty())
        return Ok(empty {});
    if (!bindings_.open()) {
        geometry_ = GeometryObservations {};
        return Ok(empty {});
    }
    geometry_.stale = !frame_current(snapshot.revision());
    if (geometry_.stale)
        return Ok(empty {});
    auto work = UiWorkProbes::span(active_work_probes_, UiWork::RelativeGeometry);
    auto counts = active_work_probes_ ? &active_work_probes_->counts(UiWork::RelativeGeometry) : nullptr;
    geometry_.invalidate(snapshot);
    const auto cutoff = geometry_.next;
    while (auto first = geometry_.pending.first_key_value()) {
        if (*first->get<0>() >= cutoff)
            break;
        auto entry = geometry_.pending.pop_first().unwrap();
        auto key = entry.get<0>();
        auto observer = *geometry_.observers.get(key).unwrap();
        if (!observer->subscriber.alive()) {
            geometry_.remove(key);
            continue;
        }
        if (entry.get<1>())
            geometry_.index(key, *observer.get(), snapshot);
        if (counts)
            ++counts->checked;
        auto value = observed_geometry(snapshot, *observer);
        if (observer->initialized && observer->published == value)
            continue;
        if (observer.get()->changed.emit(value).is_err()) {
            geometry_.pending.insert(key, false);
            return Err(UiError::Routing);
        }
        observer.get()->initialized = true;
        observer.get()->published = value;
        if (counts)
            ++counts->changed;
        if (!frame_current(snapshot.revision())) {
            geometry_.stale = !geometry_.observers.is_empty();
            break;
        }
    }
    return Ok(empty {});
}
auto UiDocument::resolve(UiId id) const -> const Node * {
    if (!id.valid() || id.session != session_ || usize(id.slot) >= slots_.len())
        return nullptr;
    const auto &slot = slots_[usize(id.slot)];
    return slot.generation == id.generation && slot.node.is_some() ? &*slot.node : nullptr;
}

auto UiDocument::property_occupied(Node &node, PresentationProperty property) -> bool {
    auto owner = node.property_owner[property_index(property)].upgrade();
    return owner.is_some() && owner->get()->active && owner->get()->owner.alive() &&
           (owner->get()->driver.is_none() || owner->get()->driver->alive());
}

auto UiDocument::effective_style(const Node &node, NodeStyle result) -> NodeStyle {
    if (node.animated.transform.is_some())
        result.transform = *node.animated.transform;
    if (node.animated.opacity.is_some())
        result.opacity = *node.animated.opacity;
    if (node.animated.width.is_some())
        result.layout.width = node.animated.width;
    if (node.animated.height.is_some())
        result.layout.height = node.animated.height;
    if (node.animated.background.is_some())
        result.background = *node.animated.background;
    return result;
}

auto UiDocument::viewport_offset(const ViewportLayout &view, Point requested) -> Point {
    if (view.metrics.boundary == ViewportBoundary::Clamped)
        return { limit(requested.x, view.metrics.maximum.x), limit(requested.y, view.metrics.maximum.y) };
    return { view.axes.horizontal ? requested.x : 0, view.axes.vertical ? requested.y : 0 };
}

void UiDocument::clamp_viewport(ViewportLayout &view) {
    view.metrics.offset = viewport_offset(view, view.requested);
    view.requested = view.metrics.offset;
}

auto UiDocument::enable_collect_trace() -> UiCollectTrace & {
    if (!collect_trace_)
        collect_trace_ = Some(Box<UiCollectTrace>::make());
    return **collect_trace_;
}

auto UiDocument::frame_repaint_pending(Serial revision) const -> bool {
    return revision == repaint_from_ && revision_ == repaint_through_ && input_base_ &&
           input_base_->revision() == revision && input_base_->data_->recorded;
}

auto UiDocument::binding_check_pending() const -> bool {
    return !weak_binding_nodes_.is_empty() || !disconnected_nodes_.is_empty() ||
           (!bindings_.open() && !bindings_closed_swept_);
}

auto UiDocument::can_route() const -> bool {
    return !routing_ && !draining_ && !animation_dispatching_ && !layout_active_ && !painting_ && !evaluating_ &&
           !editing_;
}

auto UiDocument::valid(UiId id) const -> bool {
    if (!id.valid() || id.session != session_ || usize(id.slot) >= slots_.len())
        return false;
    const auto &slot = slots_[usize(id.slot)];
    return slot.generation == id.generation && slot.node.is_some();
}

void UiDocument::notify_edit_targets() {
    if (!editing_ && !evaluating_)
        notify_targets();
}

auto UiDocument::pending_geometry_callbacks() const -> bool {
    return geometry_.stale || !geometry_.pending.is_empty() || pending_text_layouts_;
}

auto UiDocument::invalidate_viewport_observation(UiId id) -> Result<empty, UiError> {
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    if (!node->viewport)
        return Err(UiError::InvalidValue);
    auto &view = **node->viewport;
    if (view.observer) {
        view.observer->get()->published = None();
        pending_viewports_ = true;
    }
    return Ok(empty {});
}

auto UiDocument::PreparedEdit::lookup(UiId id) -> Entry * {
    auto index = indices_.get(id);
    return index ? &entries_[*index] : nullptr;
}

auto UiDocument::PreparedEdit::id(UiNodeRef ref) const -> UiId {
    return ref.batch == batch_ && ref.index < entries_.len() ? entries_[ref.index].id : UiId {};
}

auto UiDocument::PreparedEdit::state_type(UiNodeRef ref, NodeStateKey key) const -> Option<rstd::any::TypeId> {
    if (ref.batch == batch_ && ref.index < entries_.len())
        for (const auto &state : entries_[ref.index].state_types)
            if (state.key == key)
                return Some(rstd::any::TypeId(state.type));
    return None();
}

auto UiDocument::PreparedEdit::children(UiNodeRef ref) const -> slice<UiId> {
    return ref.batch == batch_ && ref.index < entries_.len() ? entries_[ref.index].children.as_slice()
                                                             : slice<UiId> {};
}

auto UiDocument::PreparedEdit::viewport_layout(UiId id, ScrollAxes axes, Option<ViewportLayoutOptions> options)
    -> Result<empty, UiError> {
    auto entry = lookup(id);
    if (!entry)
        return Err(UiError::InvalidId);
    if (entry->kind != LayoutKind::Viewport)
        return Err(UiError::InvalidValue);
    entry->axes = Some(axes);
    if (options)
        entry->viewport_layout = options;
    return Ok(empty {});
}

UiDocument::ReadScope::~ReadScope() {
    if (document_)
        document_->evaluating_ = false;
}

UiDocument::RouteScope::~RouteScope() {
    if (document_)
        document_->routing_ = false;
}

UiDocument::UiDocument()
    : slots_(detail::document_allocator()),
      deferred_paint_(detail::document_allocator()),
      repaint_after_publish_(detail::document_allocator()),
      input_changes_(detail::document_allocator()),
      input_change_index_(detail::DocumentMap<Index, usize>::make_in(detail::document_allocator())),
      changed_children_(detail::DocumentSet<Index>::make_in(detail::document_allocator())),
      input_eligibility_history_(detail::document_allocator()),
      stacking_changes_(detail::DocumentSet<Index>::make_in(detail::document_allocator())),
      weak_binding_nodes_(detail::document_allocator()),
      disconnected_nodes_(detail::DocumentMap<Index, UiId>::make_in(detail::document_allocator())),
      subcomposition_nodes_(detail::document_allocator()),
      pending_layout_(detail::document_allocator()),
      animations_(detail::document_allocator()),
      animation_completions_(detail::document_allocator()),
      lease_owner_(bindings_.make()),
      value_targets_(detail::document_allocator()),
      observed_viewports_(detail::document_allocator()),
      text_layout_observers_(detail::document_allocator()),
      paint_diagnostics_(detail::document_allocator()),
      phase_diagnostics_(detail::document_allocator()),
      phase_invalidations_(detail::document_allocator()),
      mutations_(detail::document_allocator()) {}

UiDocument::PreparedEdit::PreparedEdit() = default;

UiDocument::PreparedEdit::~PreparedEdit() = default;

auto UiDocument::find_value_target(UiId id, UiValueProperty property) -> Result<Rc<UiTargetState>, UiError> {
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    if ((property == UiValueProperty::Text && node->text.is_none()) ||
        (property == UiValueProperty::Image && node->image.is_none()))
        return Err(UiError::InvalidValue);
    value_targets_.retain([](const auto &weak) {
        return !weak.expired();
    });
    for (auto &weak : value_targets_) {
        auto target = weak.upgrade();
        if (target.is_some() && (*target)->node == id && (*target)->property == property)
            return Ok(rstd::move(*target));
    }
    if (value_targets_.len() >= usize(4096))
        return Err(UiError::Limit);
    auto target = rstd::rc::make_rc_in<UiTargetState>(detail::document_allocator(), UiTargetState { session_, id, property, lease_owner_.guard(), { true, mounted(id), node->mount_generation }, {} });
    value_targets_.push(target.downgrade());
    return Ok(rstd::move(target));
}

} // namespace vui
