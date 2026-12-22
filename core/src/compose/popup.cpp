module vui.compose;
import :popup;
using namespace rstd::prelude;
using rstd::rc::Rc;

namespace vui::compose {
namespace {
using rstd::cmp::max;
using rstd::cmp::min;

struct PopupPositionState {
    Option<Action<Point(Rect, Rect, Size)>> calculate;
    Option<Rect> anchor;
    Option<PopupAnchorWidth> match_width;
    Option<PopupPointPlacement> point;
    Option<Transform> from_window;

    auto location(Rect area, Size content) const -> Option<Point> {
        if (point && from_window) {
            auto at = from_window->map(point->position);
            const auto left = at.x - area.x, right = area.width - left;
            const auto above = at.y - area.y, below = area.height - above;
            const auto prefer_left = point->right_to_left;
            const auto flip = (prefer_left ? left : right) < content.width &&
                              (prefer_left ? right > left : left > right);
            if (prefer_left != flip)
                at.x -= content.width;
            if (below < content.height && above > below)
                at.y -= content.height;
            return Some(at);
        }
        if (calculate && anchor)
            return Some((*calculate)(*anchor, area, content));
        return None();
    }
};

struct PopupLayout {
    Insets insets;
    Rc<PopupPositionState> position;

    auto measure(LayoutMeasureContext &context, LayoutConstraints constraints) -> Result<Size, UiError> {
        if (context.child_count() == usize())
            return Err(UiError::InvalidValue);
        auto available = [](Option<Scalar> extent, Scalar inset) -> Option<Scalar> {
            if (extent.is_none())
                return {};
            return Some(max(Scalar(0), *extent - inset));
        };
        auto horizontal = insets.left + insets.right;
        auto vertical = insets.top + insets.bottom;
        LayoutConstraints limits { available(constraints.max_width, horizontal),
                                   available(constraints.max_height, vertical) };
        if (position->match_width && position->anchor) {
            auto width = position->anchor->width;
            if (limits.max_width)
                width = min(width, *limits.max_width);
            if (position->match_width->maximum)
                width = min(width, *position->match_width->maximum);
            limits.min_width = width;
            if (!position->match_width->at_least)
                limits.max_width = Some(Scalar(width));
        }
        auto panel = context.measure_child(usize(), limits);
        if (panel.is_err())
            return Err(panel.unwrap_err());
        for (usize i(1); i < context.child_count(); ++i) {
            auto overlay = context.measure_child(i, constraints);
            if (overlay.is_err())
                return Err(overlay.unwrap_err());
        }
        return Ok(Size { constraints.max_width.unwrap_or(panel->width + horizontal),
                         constraints.max_height.unwrap_or(panel->height + vertical) });
    }
    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        auto desired = context.desired_child(usize());
        if (desired.is_err())
            return Err(desired.unwrap_err());
        auto left = min(insets.left, size.width);
        auto top = min(insets.top, size.height);
        auto right = max(left, size.width - insets.right);
        auto bottom = max(top, size.height - insets.bottom);
        Rect area { left, top, right - left, bottom - top };
        Size content { min(desired->width, area.width), min(desired->height, area.height) };
        Rect panel;
        if (auto at = position->location(area, content)) {
            if (!finite(at->x) || !finite(at->y))
                return Err(UiError::InvalidValue);
            panel = { min(max(at->x, left), right - content.width), min(max(at->y, top), bottom - content.height), content.width, content.height };
        } else {
            panel = { left + (area.width - desired->width) / 2, top + (area.height - desired->height) / 2, desired->width, desired->height };
        }
        auto placed_panel = context.arrange_child(usize(), panel);
        if (placed_panel.is_err())
            return placed_panel;
        for (usize i(1); i < context.child_count(); ++i) {
            auto placed = context.arrange_child(i, { 0, 0, size.width, size.height });
            if (placed.is_err())
                return placed;
        }
        return Ok(empty {});
    }
};

struct WindowPopupLayout {
    auto measure(LayoutMeasureContext &context, LayoutConstraints constraints) -> Result<Size, UiError> {
        auto body = context.measure_child(usize(), constraints);
        if (body.is_err())
            return Err(body.unwrap_err());
        for (usize i(1); i < context.child_count(); ++i) {
            auto overlay = context.measure_child(i, { constraints.max_width, constraints.max_height });
            if (overlay.is_err())
                return Err(overlay.unwrap_err());
        }
        return body;
    }
    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        for (usize i; i < context.child_count(); ++i) {
            auto placed = context.arrange_child(i, { 0, 0, size.width, size.height });
            if (placed.is_err())
                return placed;
        }
        return Ok(empty {});
    }
};

struct WindowPopupHost {
    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        auto node = previous ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Custom, style);
        context.style(node, style);
        if (!previous)
            context.edit().layout(node, WindowPopupLayout {});
        return Ok(node);
    }
};

struct PopupSlot {
    Rc<PopupFunction> callback;
    rstd::rc::Weak<ComposeSignal> signal;
    Option<vui::Popup> popup;
    Option<Binding> binding;
    vui::PopupOptions options;
    Insets content_insets;
    Rc<PopupPositionState> position { rstd::rc::make_rc<PopupPositionState>() };
    Option<UiId> anchor;
    Option<NodeStateKey> anchor_modifier;
    Binding anchor_geometry, anchor_visibility;
    bool anchor_visible {};
    UiId root, panel;
    rstd::source_location source;
    Serial revision {};
};
struct PopupCandidate {
    UiId root, panel;
};
auto popup_error(ControlError error) -> ComposeError {
    ComposeError result(ComposeStage::Effect, error.ui);
    result.input = error.input;
    return result;
}

auto sync_popup(PopupSlot &slot) -> ComposeResult<empty> {
    if (!slot.popup)
        return Ok(empty {});
    const auto open = slot.position->point ? bool(slot.position->from_window)
                                           : !slot.position->calculate || (slot.anchor_visible && slot.position->anchor);
    if (open == slot.popup->is_open())
        return Ok(empty {});
    auto result = open ? slot.popup->open() : slot.popup->close();
    if (result.is_err())
        return Err(popup_error(result.unwrap_err()));
    return Ok(empty {});
}

void report_popup_error(PopupSlot &slot, ComposeError error) {
    if (auto owner = slot.signal.upgrade(); owner && !owner->get()->closed) {
        error.node = Some(UiId(slot.root));
        if (!error.source.line())
            error.source = slot.source;
        owner->get()->report(rstd::move(error), Some(Serial(slot.revision)));
    }
}

auto anchor_bounds(const Option<RelativeGeometry> &geometry) -> Option<Rect> {
    if (!geometry)
        return None();
    const auto &bounds = geometry->bounds;
    const auto &map = geometry->local_to_reference;
    const auto origin = map.map({ bounds.x, bounds.y });
    if (!finite(origin.x) || !finite(origin.y))
        return None();
    auto left = origin.x, right = origin.x, top = origin.y, bottom = origin.y;
    for (auto point : { map.map({ bounds.x + bounds.width, bounds.y }), map.map({ bounds.x, bounds.y + bounds.height }), map.map({ bounds.x + bounds.width, bounds.y + bounds.height }) }) {
        if (!finite(point.x) || !finite(point.y))
            return None();
        left = min(left, point.x);
        right = max(right, point.x);
        top = min(top, point.y);
        bottom = max(bottom, point.y);
    }
    Rect rect { left, top, right - left, bottom - top };
    return rect.valid() ? Some(rect) : None<Rect>();
}

void placement_changed(PopupSlot &slot, UiDocument &ui, bool resize = false) {
    auto invalidated = ui.defer(slot.root, slot.anchor_geometry.guard(), [root = slot.root, resize](UiDocument &document) {
        return resize ? document.invalidate_layout(root) : document.invalidate_placement(root);
    });
    if (invalidated.is_err()) {
        report_popup_error(slot, ComposeError(ComposeStage::Effect, Some(invalidated.unwrap_err())));
        return;
    }
    auto synced = sync_popup(slot);
    if (synced.is_err())
        report_popup_error(slot, synced.unwrap_err());
}

auto configure_placement(Rc<PopupSlot> &receiver, const PopupOptions &options, CommittedContext &context)
    -> ComposeResult<empty> {
    const auto &placement = options.placement;
    auto slot = receiver.get();
    auto &ui = context.session().document();
    Option<UiId> target;
    if (placement) {
        auto resolved = context.resolve(placement->anchor);
        if (resolved.is_ok())
            target = Some(resolved.unwrap());
    }
    const auto match_width = placement ? placement->match_width : None<PopupAnchorWidth>();
    const auto anchor_modifier = placement ? placement->anchor_modifier : None<NodeStateKey>();
    const bool width_changed = match_width != slot->position->match_width;
    const auto changed = bool(placement) != bool(slot->position->calculate) ||
                         (placement && !placement->position.same_instance(*slot->position->calculate)) ||
                         width_changed || options.point_placement != slot->position->point;
    if (target != slot->anchor || anchor_modifier != slot->anchor_modifier ||
        bool(options.point_placement) != bool(slot->position->point)) {
        Binding geometry, visibility;
        if (options.point_placement) {
            auto observed = ui.on_layout_changed(slot->root, [weak = receiver.downgrade(), &ui](const Option<ModifierCoordinates> &value) {
                auto live = weak.upgrade();
                if (!live)
                    return;
                auto &slot = *live->get();
                auto transform = value ? value->local_to_surface.inverse() : None<Transform>();
                if (transform != slot.position->from_window) {
                    slot.position.get()->from_window = transform;
                    placement_changed(slot, ui);
                }
            });
            if (observed.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(observed.unwrap_err())));
            geometry = observed.unwrap();
        } else if (target) {
            auto observe = [&](UiId reference, auto callback) {
                if (anchor_modifier)
                    return ui.on_modifier_geometry_changed(*target, *anchor_modifier, reference, rstd::move(callback));
                return ui.on_geometry_changed(*target, reference, rstd::move(callback));
            };
            auto observed = observe(slot->root, [weak = receiver.downgrade(), &ui](const Option<RelativeGeometry> &value) {
                auto live = weak.upgrade();
                if (!live)
                    return;
                auto &slot = *live->get();
                auto bounds = anchor_bounds(value);
                if (bounds == slot.position->anchor)
                    return;
                const bool resize = slot.position->match_width &&
                                    (!bounds || !slot.position->anchor || bounds->width != slot.position->anchor->width);
                slot.position.get()->anchor = bounds;
                placement_changed(slot, ui, resize);
            });
            if (observed.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(observed.unwrap_err())));
            geometry = observed.unwrap();
            // Relative visibility includes the reference. Track the anchor independently of the hidden popup.
            auto seen = observe(*target, [weak = receiver.downgrade()](const Option<RelativeGeometry> &value) {
                auto live = weak.upgrade();
                if (!live)
                    return;
                auto &slot = *live->get();
                slot.anchor_visible = value && value->visible;
                auto synced = sync_popup(slot);
                if (synced.is_err())
                    report_popup_error(slot, synced.unwrap_err());
            });
            if (seen.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(seen.unwrap_err())));
            visibility = seen.unwrap();
        }
        slot->anchor_geometry = rstd::move(geometry);
        slot->anchor_visibility = rstd::move(visibility);
        slot->anchor = target;
        slot->anchor_modifier = anchor_modifier;
        slot->anchor_visible = false;
        slot->position.get()->anchor = None();
        slot->position.get()->from_window = None();
    }
    if (changed) {
        slot->position.get()->point = options.point_placement;
        slot->position.get()->calculate = placement ? Some(Action(placement->position)) : None();
        slot->position.get()->match_width = match_width;
        if (slot->popup) {
            auto invalidated = width_changed ? ui.invalidate_layout(slot->root) : ui.invalidate_placement(slot->root);
            if (invalidated.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(invalidated.unwrap_err())));
        }
    }
    return sync_popup(*slot);
}

auto options_for(const PopupOptions &options, CommittedContext &context)
    -> ComposeResult<vui::PopupOptions> {
    vui::PopupOptions result;
    result.modal = options.modal;
    result.parent_scope = options.parent_scope;
    result.restore_focus = options.restore_focus;
    result.escape = options.escape;
    result.outside_press = options.outside_press;
    result.backdrop = options.backdrop;
    result.input = options.input;
    if (options.initial_focus.is_some()) {
        auto target = context.resolve(*options.initial_focus);
        if (target.is_err())
            return Err(target.unwrap_err());
        result.initial_focus = Some(target.unwrap());
    }
    if (options.input.pointer_boundary(options.modal) == PointerBoundary::Unrestricted && options.placement &&
        options.placement->outside_press_anchor_inside) {
        auto anchor = context.resolve(options.placement->anchor);
        if (anchor.is_ok())
            result.outside_press_exempt = Some(anchor.unwrap());
    }
    return Ok(result);
}
}

auto PopupElement::prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style)
    -> ComposeResult<UiNodeRef> {
    if (!options.content_insets.valid() || !finite(options.content_insets.left + options.content_insets.right) ||
        !finite(options.content_insets.top + options.content_insets.bottom))
        return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
    if (options.point_placement && (options.placement || !finite(options.point_placement->position.x) ||
                                    !finite(options.point_placement->position.y)))
        return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
    if (options.placement && options.placement->match_width) {
        const auto maximum = options.placement->match_width->maximum;
        if (maximum && (!finite(*maximum) || *maximum <= 0))
            return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
    }
    auto made =
        context.runtime<PopupSlot>([]() -> ComposeResult<Rc<PopupSlot>> {
            return Ok(rstd::rc::make_rc<PopupSlot>());
        });
    if (made.is_err())
        return Err(made.unwrap_err());
    auto slot = made.unwrap();
    auto node =
        previous.is_some() ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Custom, style);
    context.style(node, style);
    auto candidate = rstd::rc::make_rc<PopupCandidate>();
    context.on_prepared(
        [candidate, node](UiDocument::PreparedEdit &edit) mutable -> ComposeResult<empty> {
            auto children = edit.children(node);
            if (children.is_empty())
                return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
            candidate.get()->root = edit.id(node);
            candidate.get()->panel = children[usize()];
            return Ok(empty {});
        });
    auto signal = context.signal();
    context.on_commit([slot, candidate, callback = callback, options = options, signal, source = context.source()](CommittedContext &committed) mutable -> ComposeResult<empty> {
        slot.get()->callback = rstd::move(callback);
        slot.get()->signal = signal;
        slot.get()->source = source;
        slot.get()->root = candidate->root;
        auto owner = signal.upgrade();
        if (owner.is_some())
            slot.get()->revision = owner->get()->committed_revision;
        auto configured = options_for(options, committed);
        if (configured.is_err())
            return Err(configured.unwrap_err());
        auto values = configured.unwrap();
        if (slot->popup.is_some()) {
            if (slot->panel != candidate->panel) {
                auto changed = slot.get()->popup->set_content(candidate->panel);
                if (changed.is_err())
                    return Err(popup_error(changed.unwrap_err()));
                slot.get()->panel = candidate->panel;
            }
            if (slot->options != values) {
                auto changed = slot.get()->popup->set_options(values);
                if (changed.is_err())
                    return Err(popup_error(changed.unwrap_err()));
            }
            if (slot->content_insets != options.content_insets) {
                auto layout = committed.session().document().install_layout(
                    candidate->root,
                    PopupLayout { options.content_insets, slot->position.clone() });
                if (layout.is_err())
                    return Err(ComposeError(ComposeStage::Effect, Some(layout.unwrap_err())));
            }
        }
        slot.get()->root = candidate->root;
        slot.get()->panel = candidate->panel;
        slot.get()->options = values;
        slot.get()->content_insets = options.content_insets;
        return configure_placement(slot, options, committed);
    });
    auto target = context.target();
    context.on_mount([slot, target](CommittedContext &committed) mutable -> ComposeResult<EffectLease> {
        auto root = committed.resolve(target);
        if (root.is_err())
            return Err(root.unwrap_err());
        auto layout = committed.session().document().install_layout(
            root.unwrap(),
            PopupLayout { slot->content_insets, slot->position.clone() });
        if (layout.is_err())
            return Err(ComposeError(ComposeStage::Effect, Some(layout.unwrap_err())));
        auto bound = vui::Popup::bind(committed.session(), root.unwrap(), slot->panel, slot->options);
        if (bound.is_err())
            return Err(popup_error(bound.unwrap_err()));
        auto popup = bound.unwrap();
        auto binding = popup.on_close_requested([weak = slot.downgrade()](PopupCloseReason reason) {
            auto receiver = weak.upgrade();
            if (receiver.is_none())
                return;
            auto slot = rstd::move(*receiver);
            auto owner = slot->signal.upgrade();
            if (owner.is_none() || owner->get()->closed || !slot->callback)
                return;
            auto callback = slot->callback.clone();
            auto result = callback.get()->invoke->operator()(reason);
            if (result.is_err()) {
                auto error = result.unwrap_err();
                error.stage = ComposeStage::Action;
                error.node = Some(UiId(slot->root));
                if (!error.source.line())
                    error.source = slot->source;
                owner->get()->report(rstd::move(error), Some(Serial(slot->revision)));
            }
        });
        if (binding.is_err())
            return Err(ComposeError(ComposeStage::Effect, Some(UiError::Limit)));
        slot.get()->binding = Some(binding.unwrap());
        slot.get()->popup = Some(rstd::move(popup));
        auto opened = sync_popup(*slot.get());
        if (opened.is_err()) {
            slot.get()->binding = None();
            slot.get()->popup = None();
            return Err(opened.unwrap_err());
        }
        return Ok(EffectLease([weak = slot.downgrade()] {
            auto slot = weak.upgrade();
            if (slot.is_some()) {
                slot->get()->anchor_geometry.disconnect();
                slot->get()->anchor_visibility.disconnect();
                slot->get()->anchor = None();
                slot->get()->anchor_visible = false;
                slot->get()->position.get()->anchor = None();
                slot->get()->position.get()->point = None();
                slot->get()->position.get()->from_window = None();
                slot->get()->binding = None();
                slot->get()->popup = None();
            }
        }));
    });
    return Ok(node);
}

auto popup_host(Element body, Vec<Element> overlays, rstd::source_location source) -> Element {
    Vec<Element> children;
    children.push(rstd::move(body));
    for (auto &overlay : overlays)
        children.push(rstd::move(overlay));
    return stack(rstd::move(children), source).style(NodeStyleBuilder {}.hit_self(false).build());
}

auto window_popup_host(Element body, Vec<Element> overlays, rstd::source_location source) -> Element {
    auto host_style = NodeStyleBuilder {}.hit_self(false).build();
    Vec<Element> children;
    children.push(stack({ rstd::move(body) }, source).style(host_style));
    for (auto &overlay : overlays)
        children.push(rstd::move(overlay));
    return set_overlay_role(element(WindowPopupHost {}, rstd::move(children), source).style(host_style), OverlayRole::Host);
}

auto overlay_portal(Element content, rstd::source_location source) -> Element {
    return set_overlay_role(fragment({ rstd::move(content) }, source), OverlayRole::Portal);
}
}
