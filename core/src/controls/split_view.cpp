module vui.controls;
import :split_view;
using namespace rstd::prelude;
using rstd::rc::Rc;

namespace vui {
namespace {
struct SplitState;
auto state_key() -> NodeStateKey;
auto state_for(UiDocument &, UiId) -> Rc<SplitState>;
auto ui_error(UiError error) -> ControlError { return { Some(error), {} }; }
auto input_error(InputError error) -> ControlError { return { {}, Some(error) }; }

struct SplitState {
    struct Grip {
        Option<SplitResizeRange> resize;
        Option<SplitSide> edge;
        SplitAxisLayout expanded;
    };
    struct Preview {
        SplitSide side;
        Scalar extent, expanded_extent;
        auto operator==(const Preview &) const -> bool = default;
        auto progress() const -> Scalar { return expanded_extent > 0 ? extent / expanded_extent : 0; }
    };
    struct Grab {
        PointerKey pointer;
        SequenceId sequence;
        Grip grip;
        Scalar origin;
        Size viewport;
        Transform content_to_surface;
        bool captured {};
        Scalar leading_floor {}, trailing_floor {};
        Option<Preview> preview;
    };
    struct Pane {
        SpringTransition spring { 1 };
        Scalar progress { 1 };
        Option<Scalar> expanded_extent;
        SplitPaneMotion motion { SplitPaneMotion::Resize };
        bool expanded { true }, running {}, clipped_to_zero {}, enabled { true }, report_completion {};
        Serial generation {};
        Binding completion;
    };

    UiSession &session;
    UiId view;
    SplitViewParts parts;
    SplitLayout settings;
    SplitCollapseAnchors collapse_anchors;
    Option<SpringSpec> collapse_transition;
    Pane panes[2];
    Option<Scalar> preferences[2][2];
    Option<Size> viewport;
    Option<Grab> grab;
    Vec<PointerKey> hovered;
    bool pointer_available {}, presented {};
    SplitViewStatus published;
    PointerCursors divider_cursors;
    Signal<void(SplitViewStatus)> changed;
    Signal<void(SplitPaneCompletion)> completed;
    Binding layout, hosts[2], input, availability, geometry;
    MotionRegistration motion;

    SplitState(UiSession &session, UiId view, SplitViewParts parts, SplitLayout settings)
        : session(session), view(view), parts(parts), settings(settings) {}

    auto horizontal() const -> bool { return settings.orientation == SplitOrientation::Horizontal; }
    auto preferred(SplitSide side) -> Option<Scalar> & {
        return preferences[horizontal() ? 0 : 1][side == SplitSide::Leading ? 0 : 1];
    }
    auto host(UiId id) const -> usize { return id == parts.leading ? usize(0) : usize(1); }
    static auto index(SplitSide side) -> usize { return side == SplitSide::Leading ? usize(0) : usize(1); }
    static auto extent(SplitAxisLayout axis, SplitSide side) -> Scalar {
        return side == SplitSide::Leading ? axis.leading : axis.trailing;
    }
    auto pane_node(usize i) const -> UiId { return i == usize(0) ? parts.leading : parts.trailing; }
    auto pane_limits(usize i) const -> const SplitPaneExtent & {
        return i == usize(0) ? settings.axis.leading : settings.axis.trailing;
    }
    auto pane_visible(usize i) const -> bool {
        const auto &pane = panes[i.to_primitive()];
        const auto *active = preview(i);
        return pane_limits(i).visible && (pane.expanded || pane.running || (active && active->extent > 0));
    }
    auto preview(usize i) const -> const Preview * {
        return grab && grab->preview && index(grab->preview->side) == i ? &*grab->preview : nullptr;
    }
    auto pane_progress(usize i) const -> Scalar {
        const auto *active = preview(i);
        return active ? active->progress() : panes[i.to_primitive()].progress;
    }
    auto reveals_pane(usize i) const -> bool {
        return panes[i.to_primitive()].running || preview(i);
    }
    auto edge_divider() const -> Option<SplitSide> {
        if (!settings.axis.leading.visible || !settings.axis.trailing.visible)
            return None();
        if (collapse_anchors.leading && pane_progress(usize(0)) == 0 && panes[1].expanded)
            return Some(SplitSide::Leading);
        if (collapse_anchors.trailing && pane_progress(usize(1)) == 0 && panes[0].expanded)
            return Some(SplitSide::Trailing);
        return None();
    }
    auto main_extent(Size size) const -> Scalar { return horizontal() ? size.width : size.height; }
    auto host_layout_extent(usize i, Scalar viewport_extent) const -> Scalar {
        const auto &pane = panes[i.to_primitive()];
        if (pane.running && pane.motion == SplitPaneMotion::Slide && pane.expanded_extent)
            return *pane.expanded_extent;
        return reveals_pane(i) ? rstd::cmp::max(viewport_extent, pane_limits(i).minimum) : viewport_extent;
    }
    auto resolved_layout() const -> SplitLayout {
        auto value = settings;
        const auto &previous = preferences[horizontal() ? 0 : 1];
        if (previous[0])
            value.axis.leading.preferred = *previous[0];
        if (previous[1])
            value.axis.trailing.preferred = *previous[1];
        value.axis.leading.visible = pane_visible(usize(0));
        value.axis.trailing.visible = pane_visible(usize(1));
        value.edge_divider = edge_divider();
        auto reveal = [&](usize i) -> SplitPaneReveal {
            if (const auto *active = preview(i))
                return { active->progress(), Some(Scalar(active->expanded_extent)) };
            const auto &pane = panes[i.to_primitive()];
            return { pane.progress, pane.expanded_extent };
        };
        const auto leading_revealing = reveals_pane(usize(0));
        const auto trailing_revealing = reveals_pane(usize(1));
        if (leading_revealing || trailing_revealing)
            value.reveal = Some(SplitAxisReveal { reveal(usize(0)), reveal(usize(1)) });
        else
            value.reveal = None();
        value.preserve_divider_extent = (leading_revealing && collapse_anchors.leading) ||
                                        (trailing_revealing && collapse_anchors.trailing);
        return value;
    }
    void refresh_expanded_extents(Size size) {
        auto normal = resolved_layout().axis.layout(main_extent(size));
        if (!normal)
            return;
        if (panes[0].running && !panes[0].expanded_extent)
            panes[0].expanded_extent = Some(Scalar(normal->leading));
        if (panes[1].running && !panes[1].expanded_extent)
            panes[1].expanded_extent = Some(Scalar(normal->trailing));
    }
    auto measure(LayoutMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        if (context.node_id() == view)
            return resolved_layout().measure(context, limits);
        if (context.child_count() > usize(1))
            return Err(UiError::InvalidValue);
        auto content = limits;
        auto &main_max = horizontal() ? content.max_width : content.max_height;
        auto &main_min = horizontal() ? content.min_width : content.min_height;
        if (main_max) {
            main_min = host_layout_extent(host(context.node_id()), *main_max);
            main_max = Some(main_min);
        }
        auto cross_max = horizontal() ? content.max_height : content.max_width;
        if (cross_max)
            (horizontal() ? content.min_height : content.min_width) = *cross_max;
        Size natural {};
        if (context.child_count() == usize(1)) {
            auto measured = context.measure_child(usize(0), content);
            if (!measured)
                return Err(measured.unwrap_err());
            natural = measured.unwrap();
        }
        return Ok(Size { limits.max_width.unwrap_or(rstd::cmp::max(limits.min_width, natural.width)),
                         limits.max_height.unwrap_or(rstd::cmp::max(limits.min_height, natural.height)) });
    }
    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        if (context.node_id() != view) {
            auto i = host(context.node_id());
            if (reveals_pane(i)) {
                auto clipped = context.set_clip({ true, { 0, 0, size.width, size.height }, 0 });
                if (!clipped)
                    return clipped;
            }
            if (context.child_count() == usize(0))
                return Ok(empty {});
            auto extent = host_layout_extent(i, main_extent(size));
            auto start = i == usize(0) && pane_visible(usize(1)) ? main_extent(size) - extent : Scalar {};
            auto slot = horizontal() ? Rect { start, 0, extent, size.height } : Rect { 0, start, size.width, extent };
            auto measured = context.desired_child(usize(0));
            if (!measured)
                return Err(measured.unwrap_err());
            return context.place_child(usize(0), { slot, *measured, {} });
        }
        if (viewport != Some(size))
            for (auto &pane : panes)
                pane.expanded_extent = None();
        refresh_expanded_extents(size);
        auto placed = resolved_layout().arrange(context, size);
        if (placed)
            viewport = Some(size);
        return placed;
    }
    auto grip_target() const -> Option<Grip> {
        if (!parts.divider || !viewport || !pointer_available)
            return None();
        const auto available = main_extent(*viewport);
        const auto layout = resolved_layout();
        auto range = layout.axis.resize_range(available);
        if (!range)
            return None();
        if (!collapse_anchors.leading && !collapse_anchors.trailing)
            return *range ? Some(Grip { .resize = range.unwrap() }) : None<Grip>();
        if (available < layout.axis.leading.minimum + layout.axis.divider + layout.axis.trailing.minimum ||
            layout.axis.divider == 0 ||
            (!layout.edge_divider && (!layout.axis.leading.visible || !layout.axis.trailing.visible)))
            return None();
        auto axis = layout.axis;
        axis.leading.visible = axis.trailing.visible = true;
        auto expanded = axis.layout(available);
        return expanded ? Some(Grip { range.unwrap(), layout.edge_divider, expanded.unwrap() }) : None<Grip>();
    }
    auto status() const -> SplitViewStatus {
        const bool resizable = grip_target().is_some();
        return { settings.orientation, resizable, grab && grab->captured, resizable && !hovered.is_empty() };
    }
    void publish() {
        auto current = status();
        if (published == current)
            return;
        if (published.resizable != current.resizable && parts.divider)
            (void)session.input().set_pointer_cursors(*parts.divider, current.resizable ? divider_cursors : PointerCursors {});
        published = current;
        (void)changed.emit(current);
    }
    void cancel_grab() {
        if (!grab)
            return;
        const auto old = discard_grab();
        auto &router = session.input();
        // Geometry observers run in a routing scope; the router queues this cancellation.
        if (parts.divider && router.captured(old.pointer.pointer, old.pointer.device) == parts.divider)
            (void)router.cancel_subtree(*parts.divider);
    }
    auto discard_grab() -> Grab {
        auto old = grab.take().unwrap();
        if (old.preview) {
            (void)sync_hosts();
            (void)session.document().invalidate_layout(view);
        }
        return old;
    }
    auto sync_hosts() -> Result<empty, UiError> {
        auto &ui = session.document();
        for (usize i {}; i < usize(2); ++i) {
            NodeStyle style;
            style.visible = pane_visible(i);
            const auto &pane = panes[i.to_primitive()];
            style.enabled = pane.enabled && pane.expanded;
            auto applied = ui.patch_style(
                pane_node(i),
                NodeStylePatch::select(style, { NodeStyleField::Visible, NodeStyleField::Enabled }));
            if (!applied)
                return applied;
        }
        return parts.divider ? ui.set_visible(*parts.divider, resolved_layout().shows_divider())
                             : Result<empty, UiError>(Ok(empty {}));
    }
    auto complete_after_layout(usize i) -> Result<empty, UiError> {
        auto &ui = session.document();
        auto &pane = panes[i.to_primitive()];
        auto id = view;
        auto generation = pane.generation;
        auto observer = ui.on_geometry_changed(view, view, [&ui, id, i, generation](const auto &geometry) {
            auto current = state_for(ui, id);
            if (!current)
                return;
            auto &state = *current.get();
            auto &pane = state.panes[i.to_primitive()];
            if (pane.generation != generation)
                return;
            pane.completion.disconnect();
            if (geometry && geometry->visible)
                (void)state.completed.emit({ i == usize(0) ? SplitSide::Leading : SplitSide::Trailing, pane.expanded });
        });
        if (!observer)
            return Err(observer.unwrap_err());
        pane.completion = rstd::move(observer).unwrap();
        return Ok(empty {});
    }
    auto set_expanded(usize i, bool expanded, Option<SpringSpec> spring, SplitPaneMotion mode,
                      Option<Preview> from = {})
        -> Result<empty, ControlError> {
        auto &pane = panes[i.to_primitive()];
        const auto changed = pane.expanded != expanded;
        if (!changed && !from)
            return Ok(empty {});
        auto &ui = session.document();
        auto now = ui.animation_sample_time().unwrap_or(0);
        pane.completion.disconnect();
        ++pane.generation;
        pane.expanded = expanded;
        pane.report_completion = changed;
        const bool animate = spring && viewport && presented && pane_limits(i).visible;
        if (animate) {
            if (from) {
                pane.spring.snap(from->progress(), now);
                pane.expanded_extent = Some(Scalar(from->expanded_extent));
            } else if (pane.clipped_to_zero)
                pane.spring.snap(0, now);
            pane.motion = mode;
            pane.spring.retarget(expanded ? 1 : 0, now, *spring);
            pane.running = true;
            pane.progress = rstd::cmp::max(Scalar {}, pane.spring.sample(now).value);
            refresh_expanded_extents(*viewport);
            if (!session.motion().request(motion.id))
                return Err(ui_error(UiError::Routing));
        } else {
            snap(pane, now);
        }
        pane.clipped_to_zero = !expanded && pane.progress == 0;
        cancel_grab();
        auto styled = sync_hosts();
        if (!styled)
            return Err(ui_error(styled.unwrap_err()));
        auto invalidated = ui.invalidate_layout(pane_node(i));
        if (!invalidated)
            return Err(ui_error(invalidated.unwrap_err()));
        if (changed && !animate && viewport && presented && pane_limits(i).visible) {
            auto done = complete_after_layout(i);
            if (!done)
                return Err(ui_error(done.unwrap_err()));
        }
        publish();
        return Ok(empty {});
    }
    static void snap(Pane &pane, Serial now) {
        pane.progress = pane.expanded ? 1 : 0;
        pane.spring.snap(pane.progress, now);
        pane.expanded_extent = None();
        pane.running = false;
        pane.clipped_to_zero = !pane.expanded;
    }
    auto finish_pane(usize i, Serial now, bool notify) -> Result<empty, UiError> {
        auto &pane = panes[i.to_primitive()];
        snap(pane, now);
        auto invalidated = session.document().invalidate_layout(pane_node(i));
        if (!invalidated)
            return invalidated;
        return notify && pane.report_completion ? complete_after_layout(i) : Result<empty, UiError>(Ok(empty {}));
    }
    void view_placed(const Option<RelativeGeometry> &placement) {
        presented = placement && placement->visible;
        if (grab && (!presented || !viewport || grab->viewport != *viewport))
            cancel_grab();
        if (!presented) {
            auto now = session.document().animation_sample_time().unwrap_or(0);
            bool settled {};
            for (usize i {}; i < usize(2); ++i) {
                auto &pane = panes[i.to_primitive()];
                pane.completion.disconnect();
                if (pane.running) {
                    (void)finish_pane(i, now, false);
                    settled = true;
                }
            }
            if (settled)
                (void)sync_hosts();
        }
        publish();
    }
    auto sample(MotionContext &context, FrameTiming) -> Result<MotionStatus, MotionError> {
        bool needs_layout {}, running {};
        for (usize i {}; i < usize(2); ++i) {
            auto &pane = panes[i.to_primitive()];
            if (!pane.running)
                continue;
            if (!pane.spring.running(context.now_ns())) {
                if (!finish_pane(i, context.now_ns(), true))
                    return Err(MotionError::Unavailable);
                needs_layout = true;
                continue;
            }
            auto p = rstd::cmp::max(Scalar {}, pane.spring.sample(context.now_ns()).value);
            pane.clipped_to_zero |= !pane.expanded && p == 0;
            if (pane.clipped_to_zero)
                p = 0;
            needs_layout |= p != pane.progress;
            pane.progress = p;
            running = true;
        }
        if (needs_layout && (!sync_hosts() || !session.document().invalidate_layout(view)))
            return Err(MotionError::Unavailable);
        if (running)
            context.request_frame().unwrap();
        return Ok(running ? MotionStatus::Running : MotionStatus::Idle);
    }
    auto position(Point surface, const Transform &content_to_surface) const -> Option<Scalar> {
        auto inverse = content_to_surface.inverse();
        if (!inverse)
            return None();
        auto point = inverse->map(surface);
        auto value = horizontal() ? point.x : point.y;
        return finite(value) ? Some(value) : None<Scalar>();
    }
    auto drag_floor(const Grip &grip, SplitSide side) const -> Scalar {
        if (!grip.resize)
            return extent(grip.expanded, side);
        if (grip.resize->side == side)
            return grip.resize->minimum;
        auto axis = resolved_layout().axis;
        auto &fixed = grip.resize->side == SplitSide::Leading ? axis.leading : axis.trailing;
        fixed.preferred = grip.resize->maximum;
        auto geometry = axis.layout(main_extent(*viewport));
        return extent(geometry ? *geometry : grip.expanded, side);
    }
    static auto preview_travel(const Grab &drag, SplitSide side, Scalar delta) -> Scalar {
        const auto leading = side == SplitSide::Leading;
        const auto inward = leading ? delta : -delta;
        const auto floor = leading ? drag.leading_floor : drag.trailing_floor;
        return drag.grip.edge ? inward : floor - extent(drag.grip.expanded, side) - inward;
    }
    void resize(const SplitResizeRange &range, Scalar delta, UiDocument &ui) {
        auto extent = range.preferred_after(delta);
        auto &value = preferred(range.side);
        if (extent && (!value || *value != *extent) && ui.invalidate_layout(view))
            value = Some(Scalar(*extent));
    }
    void update_drag(Scalar delta, UiDocument &ui) {
        auto &drag = *grab;
        if (!drag.grip.edge && drag.grip.resize)
            resize(*drag.grip.resize, delta, ui);
        Option<Preview> next;
        if (drag.grip.edge) {
            const auto side = *drag.grip.edge;
            const auto distance = preview_travel(drag, side, delta);
            const auto expanded = extent(drag.grip.expanded, side);
            if (distance > 0 && expanded > 0)
                next = Some(Preview { side, rstd::min(distance, expanded), expanded });
        } else {
            const auto side = delta < 0 ? SplitSide::Leading : SplitSide::Trailing;
            const auto leading = side == SplitSide::Leading;
            const auto floor = leading ? drag.leading_floor : drag.trailing_floor;
            const auto distance = preview_travel(drag, side, delta);
            if ((leading ? collapse_anchors.leading : collapse_anchors.trailing) && distance > 0)
                next = Some(Preview { side, rstd::cmp::max(Scalar {}, floor - distance), floor });
        }
        if (drag.preview == next)
            return;
        const bool sync = !drag.preview || !next || drag.preview->side != next->side ||
                          (drag.preview->extent == 0) != (next->extent == 0);
        drag.preview = next;
        if (sync)
            (void)sync_hosts();
        (void)ui.invalidate_layout(view);
    }
    void finish_grab(EventContext &context, Scalar delta) {
        (void)context.release_pointer();
        if (finite(delta))
            update_drag(delta, context.document());
        const auto drag = grab.take().unwrap();
        if (!drag.preview)
            return;
        const auto side = drag.preview->side;
        const auto crossed = finite(delta) && preview_travel(drag, side, delta) >= collapse_anchors.threshold;
        const auto expanded = drag.grip.edge ? crossed : !crossed;
        const auto settled = set_expanded(index(side), expanded, collapse_transition, SplitPaneMotion::Resize, drag.preview);
        if (settled && !expanded && !drag.grip.edge && drag.grip.resize)
            preferred(drag.grip.resize->side) = Some(Scalar(drag.grip.resize->initial));
    }
    void handle(EventContext &context, const RoutedEvent &event) {
        const auto &in = event.input;
        const PointerKey pointer { in.device, in.pointer };
        const bool owns = grab && grab->pointer == pointer && grab->sequence == in.sequence;
        if (in.type == EventType::CaptureLost || in.type == EventType::PointerCancel ||
            in.type == EventType::PointerLeave) {
            if (in.type != EventType::CaptureLost)
                hovered.retain([&](auto item) {
                    return item != pointer;
                });
            if (owns && in.type != EventType::PointerLeave)
                (void)discard_grab();
            publish();
            return;
        }
        if (in.type == EventType::PointerEnter) {
            if (in.pointer_kind != PointerKind::Touch) {
                bool found {};
                for (auto item : hovered)
                    found |= item == pointer;
                if (!found)
                    hovered.push(PointerKey(pointer));
            }
            publish();
            return;
        }
        if (in.type == EventType::CaptureGained) {
            if (owns) {
                grab->captured = true;
                publish();
            }
            return;
        }
        if (in.type != EventType::PointerDown && in.type != EventType::PointerUp && in.type != EventType::PointerMove)
            return;
        const auto touch = in.pointer_kind == PointerKind::Touch;
        if (in.type != EventType::PointerMove && !touch && in.button != PointerButton::Primary)
            return;
        if ((in.type == EventType::PointerDown && grab) || (in.type != EventType::PointerDown && !owns))
            return;

        auto snapshot = session.input().snapshot();
        if (!snapshot)
            return;
        // The divider moves during the grab, so measure the pointer in the view.
        auto transform = snapshot->content_to_surface(view);
        auto point = transform ? position(in.position, *transform) : None<Scalar>();
        if (in.type == EventType::PointerDown) {
            if (!point || !grip_target())
                return;
            auto now = context.document().animation_sample_time().unwrap_or(0);
            bool settled {};
            for (usize i {}; i < usize(2); ++i)
                if (panes[i.to_primitive()].running) {
                    if (!finish_pane(i, now, true))
                        return;
                    settled = true;
                }
            if (settled && !sync_hosts())
                return;
            auto target = grip_target();
            if (!target)
                return;
            auto mode =
                in.pointer_kind == PointerKind::Mouse ? PointerCaptureMode::Exclusive : PointerCaptureMode::Routed;
            if (!context.capture_pointer(mode))
                return;
            const auto leading_floor = collapse_anchors.leading ? drag_floor(*target, SplitSide::Leading) : 0;
            const auto trailing_floor = collapse_anchors.trailing ? drag_floor(*target, SplitSide::Trailing) : 0;
            grab = Some(Grab { pointer, in.sequence, *target, *point, *viewport, *transform, session.input().captured(pointer.pointer, pointer.device) == parts.divider, leading_floor, trailing_floor });
        } else {
            if (!point || !viewport || *viewport != grab->viewport || *transform != grab->content_to_surface) {
                (void)discard_grab();
                (void)context.release_pointer();
            } else if (grab->captured) {
                const auto delta = *point - grab->origin;
                if (in.type == EventType::PointerUp)
                    finish_grab(context, delta);
                else if (finite(delta))
                    update_drag(delta, context.document());
            }
        }
        context.prevent_default();
        context.stop_propagation();
        publish();
    }
};

auto state_key() -> NodeStateKey { return { rstd::any::TypeId::of<SplitState>(), 0 }; }
auto state_for(UiDocument &ui, UiId id) -> Rc<SplitState> {
    auto stored = ui.state<Rc<SplitState>>(id, state_key());
    return stored ? *stored : Rc<SplitState> {};
}
auto valid(const SplitLayout &layout) -> bool {
    return (layout.orientation == SplitOrientation::Horizontal || layout.orientation == SplitOrientation::Vertical) &&
           !layout.reveal && !layout.edge_divider && !layout.preserve_divider_extent && layout.axis.layout().is_ok();
}
} // namespace

auto SplitView::attach(UiSession &session, UiId view, SplitViewParts parts, SplitLayout layout)
    -> Result<empty, ControlError> {
    auto &ui = session.document();
    if (!valid(layout) || state_for(ui, view))
        return Err(ui_error(UiError::InvalidValue));
    {
        UiEditBatch probe;
        auto node = probe.existing(view);
        auto leading = probe.existing(parts.leading);
        auto trailing = probe.existing(parts.trailing);
        auto prepared = ui.prepare(rstd::move(probe));
        if (!prepared)
            return Err(ui_error(prepared.unwrap_err().code));
        auto children = prepared->children(node);
        if (children.len() != (parts.divider ? usize(3) : usize(2)) || children[usize(0)] != parts.leading ||
            children[usize(1)] != parts.trailing || (parts.divider && children[usize(2)] != *parts.divider) ||
            prepared->children(leading).len() > usize(1) || prepared->children(trailing).len() > usize(1))
            return Err(ui_error(UiError::InvalidValue));
    }
    auto state = rstd::rc::make_rc<SplitState>(session, view, parts, layout);
    auto &value = *state.get();
    auto motion = session.motion().bind(state.downgrade());
    if (!motion)
        return Err(ui_error(UiError::Routing));
    value.motion = rstd::move(motion).unwrap();
    for (usize i {}; i < usize(2); ++i) {
        auto node = value.pane_node(i);
        auto style = ui.base_style(node);
        if (!style)
            return Err(ui_error(style.unwrap_err()));
        value.panes[i.to_primitive()].enabled = style->enabled;
        auto host = ui.bind_layout(node, state.downgrade());
        if (!host)
            return Err(ui_error(host.unwrap_err()));
        value.hosts[i.to_primitive()] = rstd::move(host).unwrap();
    }
    if (parts.divider) {
        auto input =
            session.input().bind_behavior(*parts.divider, state.downgrade(), InputDelivery::EverySample, state_key());
        if (!input)
            return Err(input_error(input.unwrap_err()));
        value.input = rstd::move(input).unwrap();

        auto available =
            session.input().on_pointer_availability_changed(*parts.divider, [weak = state.downgrade()](bool on) {
                if (auto current = weak.upgrade()) {
                    auto &split = *current->get();
                    split.pointer_available = on;
                    if (!on) {
                        split.cancel_grab();
                        split.hovered.clear();
                    }
                    split.publish();
                }
            });
        if (!available)
            return Err(input_error(available.unwrap_err()));
        value.availability = rstd::move(available).unwrap();
        value.pointer_available = session.input().pointer_available(*parts.divider);
    }
    auto geometry = ui.on_geometry_changed(view, view, [weak = state.downgrade()](const auto &placement) {
        if (auto current = weak.upgrade())
            current->get()->view_placed(placement);
    });
    if (!geometry)
        return Err(ui_error(geometry.unwrap_err()));
    value.geometry = rstd::move(geometry).unwrap();
    auto visibility = value.sync_hosts();
    if (!visibility)
        return Err(ui_error(visibility.unwrap_err()));
    auto bound = ui.bind_layout(view, state.downgrade());
    if (!bound)
        return Err(ui_error(bound.unwrap_err()));
    value.layout = rstd::move(bound).unwrap();
    auto attached = ui.attach_state(view, rstd::move(state), state_key());
    return attached ? Result<empty, ControlError>(Ok(empty {})) : Err(ui_error(attached.unwrap_err()));
}

auto SplitView::configure(UiDocument &ui, UiId view, SplitLayout layout) -> Result<empty, ControlError> {
    auto state = state_for(ui, view);
    if (!state)
        return Err(ui_error(UiError::InvalidId));
    if (!valid(layout))
        return Err(ui_error(UiError::InvalidValue));
    auto &value = *state.get();
    if (value.settings == layout)
        return Ok(empty {});
    const auto rotated = value.settings.orientation != layout.orientation;
    value.settings = layout;
    const auto now = ui.animation_sample_time().unwrap_or(0);
    for (usize i {}; i < usize(2); ++i) {
        auto &pane = value.panes[i.to_primitive()];
        if (!value.pane_limits(i).visible) {
            pane.completion.disconnect();
            ++pane.generation;
        }
        if (pane.running && (rotated || !value.pane_limits(i).visible)) {
            auto done = value.finish_pane(i, now, value.pane_limits(i).visible);
            if (!done)
                return Err(ui_error(done.unwrap_err()));
        }
        pane.expanded_extent = None();
    }
    value.cancel_grab();
    auto visibility = value.sync_hosts();
    if (!visibility)
        return Err(ui_error(visibility.unwrap_err()));
    auto invalidated = ui.invalidate_layout(view);
    if (!invalidated)
        return Err(ui_error(invalidated.unwrap_err()));
    value.publish();
    return Ok(empty {});
}

auto SplitView::status(UiDocument &ui, UiId view) -> Result<SplitViewStatus, UiError> {
    auto state = state_for(ui, view);
    return state ? Result<SplitViewStatus, UiError>(Ok(state.get()->status())) : Err(UiError::InvalidId);
}

auto SplitView::set_collapse_anchors(UiDocument &ui, UiId view, SplitCollapseAnchors anchors,
                                     Option<SpringSpec> transition) -> Result<empty, ControlError> {
    auto state = state_for(ui, view);
    if (!state)
        return Err(ui_error(UiError::InvalidId));
    if (!finite(anchors.threshold) || anchors.threshold <= 0 || (transition && !transition->valid()))
        return Err(ui_error(UiError::InvalidValue));
    auto &value = *state.get();
    value.collapse_transition = transition;
    if (value.collapse_anchors == anchors)
        return Ok(empty {});
    value.collapse_anchors = anchors;
    value.cancel_grab();
    auto visibility = value.sync_hosts();
    if (!visibility)
        return Err(ui_error(visibility.unwrap_err()));
    auto invalidated = ui.invalidate_layout(view);
    if (!invalidated)
        return Err(ui_error(invalidated.unwrap_err()));
    value.publish();
    return Ok(empty {});
}

auto SplitView::set_divider_cursors(UiDocument &ui, UiId view, PointerCursors cursors) -> Result<empty, ControlError> {
    auto state = state_for(ui, view);
    if (!state)
        return Err(ui_error(UiError::InvalidId));
    auto &value = *state.get();
    if (value.parts.divider) {
        auto result = value.session.input().set_pointer_cursors(*value.parts.divider,
                                                                value.status().resizable ? cursors : PointerCursors {});
        if (!result)
            return Err(input_error(result.unwrap_err()));
    }
    value.divider_cursors = cursors;
    return Ok(empty {});
}

auto SplitView::pane_status(UiDocument &ui, UiId view, SplitSide side) -> Result<SplitPaneStatus, UiError> {
    auto state = state_for(ui, view);
    if (!state)
        return Err(UiError::InvalidId);
    if (side != SplitSide::Leading && side != SplitSide::Trailing)
        return Err(UiError::InvalidValue);
    const auto i = SplitState::index(side);
    const auto &pane = state.get()->panes[i.to_primitive()];
    return Ok(SplitPaneStatus { pane.expanded, state.get()->reveals_pane(i) || pane.completion.alive(), state.get()->pane_progress(i) });
}

auto SplitView::set_expanded(UiDocument &ui, UiId view, SplitSide side, bool expanded, Option<SpringSpec> spring,
                             SplitPaneMotion mode)
    -> Result<empty, ControlError> {
    auto state = state_for(ui, view);
    if (!state)
        return Err(ui_error(UiError::InvalidId));
    if ((side != SplitSide::Leading && side != SplitSide::Trailing) || (spring && !spring->valid()) ||
        (mode != SplitPaneMotion::Resize && mode != SplitPaneMotion::Slide))
        return Err(ui_error(UiError::InvalidValue));
    return state.get()->set_expanded(SplitState::index(side), expanded, spring, mode);
}

auto SplitView::observe(UiDocument &ui, UiId view, Observer observer) -> Result<Binding, ControlError> {
    auto state = state_for(ui, view);
    if (!state)
        return Err(ui_error(UiError::InvalidId));
    auto connected = state.get()->changed.connect(
        ui.bindings(),
        [callback = rstd::move(observer)](SplitViewStatus value) mutable {
            (*callback)(value);
        });
    return connected ? Result<Binding, ControlError>(Ok(rstd::move(connected).unwrap()))
                     : Err(ui_error(UiError::Limit));
}
auto SplitView::observe_completion(UiDocument &ui, UiId view, CompletionObserver observer)
    -> Result<Binding, ControlError> {
    auto state = state_for(ui, view);
    if (!state)
        return Err(ui_error(UiError::InvalidId));
    auto connected = state.get()->completed.connect(
        ui.bindings(),
        [callback = rstd::move(observer)](SplitPaneCompletion value) mutable {
            (*callback)(value);
        });
    return connected ? Result<Binding, ControlError>(Ok(rstd::move(connected).unwrap()))
                     : Err(ui_error(UiError::Limit));
}
} // namespace vui
