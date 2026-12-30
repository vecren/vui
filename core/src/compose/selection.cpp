module;
#include <rstd/macro.hpp>
module vui.compose;
import :selection;
import :element;
import :types;
import :focus;
import :long_press;
import :pointer_cursor;
import :modifier.node;
import :lifecycle;
import :callables;
import vui;
import rstd;

using namespace rstd::prelude;
using rstd::rc::Rc;
using namespace rstd::literals;

namespace vui {
auto hard_line_range(const TextLayout &layout, Index at) -> Option<TextRange> {
    if (!layout.boundaries().contains(at))
        return None();
    const auto bytes = layout.text().as_bytes();
    const auto line_break = [&](Index i) {
        return bytes[usize(i)] == u8('\n') || bytes[usize(i)] == u8('\r');
    };
    TextRange range { at, at };
    while (range.start && !line_break(range.start - 1))
        --range.start;
    while (usize(range.end) < bytes.len() && !line_break(range.end))
        ++range.end;
    return Some(range);
}

void SelectionPresentation::paint_handles(Canvas &canvas) const {
    auto tint = highlight;
    tint.a = 1;
    for (const auto &point : { start_handle, end_handle })
        if (point)
            canvas.rect({ point->x - 5, point->y - 5, 10, 10 }, tint, 5);
}
SelectionContainer::SelectionContainer(ReadSelectionOptions options) : options_(rstd::move(options)) {
    if (!options_.group.get())
        options_.group = rstd::rc::make_rc<SelectionGroup>();
    if (!options_.region.get())
        options_.region = rstd::rc::make_rc<SelectionRegion>();
}
auto SelectionContainer::state() const -> Option<SelectionState> {
    if (!options_.group->owns(*options_.region))
        return None();
    return options_.group->state();
}
auto SelectionContainer::selected_text() const -> Option<String> {
    if (!options_.group->owns(*options_.region))
        return None();
    return options_.group->selected_text();
}
void SelectionContainer::clear() {
    if (options_.group->owns(*options_.region))
        options_.group.get()->clear();
}
namespace selection_detail {
using SelectionPainter = void (*)(SelectionTarget, PaintContext &, const SelectionPresentation &);
struct PlainText {
    static void paint(SelectionTarget target, PaintContext &context, const SelectionPresentation &selection) {
        auto &canvas = context.canvas();
        if (context.phase() != PaintPhase::TextBackground) {
            selection.paint_handles(canvas);
            return;
        }
        if (!selection.range || selection.range->start == selection.range->end)
            return;
        if (auto plain = target.document.text_placement(target.id)) {
            auto boxes = plain->layout.range_boxes({ selection.range->start.offset, selection.range->end.offset });
            if (boxes)
                for (const auto &box : *boxes) {
                    const auto &rect = box.bounds;
                    canvas.rect({ plain->origin.x + rect.x, plain->origin.y + rect.y, rect.width, rect.height }, selection.highlight, 2);
                }
        }
    }
};
}
}
namespace rstd {
using namespace vui;
template <>
struct Impl<Selectable, selection_detail::PlainText> : ImplBase<selection_detail::PlainText> {
    auto revision(SelectionTarget target) const -> Serial { return target.document.text_revision(target.id).unwrap_or(Serial {}); }
    auto extent(SelectionTarget target) const -> Option<SelectionRange> {
        if (auto plain = target.document.text_placement(target.id))
            return Some(SelectionRange { {}, { 0, Index(plain->layout.text()->len().to_primitive()) } });
        return None();
    }
    auto valid(SelectionTarget target, SelectionPosition at) const -> bool {
        auto plain = target.document.text_placement(target.id);
        return !at.source && plain && plain->layout.boundaries().contains(at.offset);
    }
    auto before(SelectionTarget, SelectionPosition a, SelectionPosition b) const -> bool { return a.offset < b.offset; }
    auto hit(SelectionTarget target, Point pt, bool exact) const -> Option<SelectionPosition> {
        if (auto plain = target.document.text_placement(target.id)) {
            auto at = plain->layout.hit_grapheme({ pt.x - plain->origin.x, pt.y - plain->origin.y });
            if (at && (!exact || at->inside))
                return Some(SelectionPosition { 0, at->byte_index });
        }
        return None();
    }
    auto text(SelectionTarget target, SelectionRange range) const -> String {
        if (auto plain = target.document.text_placement(target.id))
            if (auto value = plain->layout.text()->get(usize(range.start.offset), usize(range.end.offset)))
                return String::make(*value);
        return {};
    }
    auto caret(SelectionTarget target, SelectionPosition at) const -> Option<Rect> {
        if (auto plain = target.document.text_placement(target.id))
            if (auto box = plain->layout.caret(at.offset)) {
                const auto &b = box->bounds;
                return Some(Rect { plain->origin.x + b.x, plain->origin.y + b.y, b.width, b.height });
            }
        return None();
    }
    auto expand(SelectionTarget target, SelectionPosition at, bool word) const -> Option<SelectionRange> {
        if (auto plain = target.document.text_placement(target.id)) {
            if (word) {
                if (auto span = plain->layout.boundaries().word_at(at.offset))
                    return Some(SelectionRange { { 0, span->range.start }, { 0, span->range.end } });
            } else if (auto span = hard_line_range(plain->layout, at.offset))
                return Some(SelectionRange { { 0, span->start }, { 0, span->end } });
        }
        return None();
    }
    auto menu(SelectionTarget, Point, bool, Option<Serial>) const -> SelectionMenuInfo { return {}; }
};
}

namespace vui::selection_detail {
struct ReadSelection {
    using Position = SelectionPosition;
    ReadSelectionOptions options;
    Rc<dyn<Selectable>> provider;
    SelectionPainter painter {};
    Registration weak;
    UiSession *session {};
    UiId id {};
    Serial revision {};
    Position menu {};
    Option<SelectionRange> portion;
    bool retained {};
    auto group() const -> const SelectionGroup & { return *options.group.get(); }
    auto group() -> SelectionGroup & { return *options.group.get(); }
    auto target() const -> SelectionTarget { return { session->document(), id }; }
    auto fresh() const -> bool { return session && revision == provider->revision(target()); }
    auto extent() const -> Option<SelectionRange> { return provider->extent(target()); }
    auto hit(Point pt, bool exact = false) const -> Option<Position> { return provider->hit(target(), pt, exact); }
    auto valid(Position at) const -> bool { return provider->valid(target(), at); }
    auto before(Position a, Position b) const -> bool { return provider->before(target(), a, b); }
    auto caret(Position at) const -> Option<Rect> { return provider->caret(target(), at); }
    auto same_region(const ReadSelection &other) const -> bool {
        return this == &other || (session == other.session && options.region.get() && options.region.get() == other.options.region.get() && options.group.get() == other.options.group.get());
    }
    void invalidate_region() {
        for (const auto [_, registration] : group().registrar_.nodes.iter()) {
            if (auto node = registration->upgrade(); node && same_region(**node))
                node->get()->invalidate();
        }
    }
    auto all_selected() const -> bool {
        if (!group().whole_)
            return false;
        auto owner = group().current_.upgrade();
        return owner && same_region(**owner);
    }
    void clear_whole() {
        if (group().whole_) {
            group().whole_ = None();
            invalidate_region();
        }
    }
    Option<PointerKey> pointer;
    Point last_click_local;
    Serial last_click_time {};
    Index clicks {};
    bool dragging {}, keeping_selection {}, scroll_pending {};
    compose::EffectLease touch_hold;
    auto bind_hold(compose::BehaviorContext &context) -> compose::ComposeResult<empty> {
        touch_hold.close();
        auto hold = compose::bind_touch_hold(context, [receiver = weak.clone()](const compose::LongPressEvent &event) {
            if (auto node = receiver.upgrade())
                node->get()->hold(event);
        });
        if (!hold)
            return Err(hold.unwrap_err());
        touch_hold = hold.unwrap();
        return Ok(empty {});
    }
    Point drag_position;
    void begin_press(PointerKey key, Point position) {
        pointer = Some(key);
        drag_position = position;
        dragging = false;
    }
    Option<MotionRegistration> scrolling;
    void queue_scroll() {
        if (scroll_pending)
            return;
        auto queued = session->defer_after_input([receiver = weak.clone()] {
            auto node = receiver.upgrade();
            if (!node)
                return false;
            auto &selection = *node->get();
            selection.scroll_pending = false;
            return selection.scroll();
        });
        scroll_pending = queued.is_ok();
    }
    auto sample(MotionContext &context, FrameTiming) -> Result<MotionStatus, MotionError> {
        if (!pointer || !dragging || !scrolling)
            return Ok(MotionStatus::Finished);
        queue_scroll();
        context.request_frame().unwrap();
        return Ok(MotionStatus::Running);
    }
    auto scroll() -> bool {
        if (!pointer || !dragging || session->input().captured(pointer->pointer, pointer->device) != Some(id)) {
            scrolling = None();
            return false;
        }
        auto snapshot = session->input().snapshot();
        if (!snapshot)
            return false;
        auto transform = snapshot->local_to_surface(id);
        if (!transform || !transform->inverse())
            return false;
        auto local = transform->inverse()->map(drag_position);
        const bool changed = drag(drag_position);
        auto reveal = session->document().bring_into_view(*snapshot, id, Some(Rect { local.x, local.y, 1, 1 }));
        if (!reveal || !reveal->scrolled_viewports)
            scrolling = None();
        else if (!scrolling) {
            auto motion = session->motion().bind(weak.clone(), { .notify_end = false });
            if (motion)
                scrolling = Some(motion.unwrap());
        }
        return changed || scrolling.is_some();
    }
    struct PendingCopy {
        Serial id;
        compose::OptionalAction<void(bool)> complete;
    };
    Option<PendingCopy> pending;
    Option<Serial> pressed_link;

    auto owner() const -> bool {
        auto current = group().current_.upgrade();
        return current && current->get() == this;
    }
    auto active() const -> bool { return owner() && group().selected(); }
    void invalidate() {
        if (session)
            (void)session->document().invalidate_paint(id);
    }
    void clear_parts() {
        for (const auto &entry : group().parts_) {
            if (auto ref = entry.upgrade()) {
                ref->get()->portion = None();
                ref->get()->invalidate();
            }
        }
        group().parts_.clear();
    }
    void stop() {
        keeping_selection = dragging = false;
        pointer = None();
        scrolling = None();
        pressed_link = None();
    }
    void reset() {
        if (owner()) {
            clear_parts();
            clear_whole();
            group().selection_ = {};
            group().handles_ = false;
        }
        stop();
    }
    void subscribe() { group().registrar_.nodes.insert(UiId(id), weak.clone()); }
    void release() {
        if (owner() || portion)
            group().clear();
        group().registrar_.remove(*this);
        stop();
        pending = None();
    }
    void claim(bool extend = false) {
        if (auto old = group().current_.upgrade()) {
            if (extend && same_region(**old)) {
                old->get()->clear_whole();
                old->get()->stop();
            } else
                old->get()->reset();
        }
        group().current_ = weak.clone();
    }
    void select(Position a, Position b);
    void select_all();
    auto drag(Point surface) -> bool;
    using Placed = SelectionRegistrar::Placed;
    void apply(SelectionEndpoint anchor, SelectionEndpoint cursor, Vec<Placed> nodes);
    auto text() const -> String {
        if (group().whole_)
            return group().whole_->clone();
        String result;
        for (const auto &entry : group().parts_) {
            auto node = entry.upgrade();
            if (!node || !(*node)->portion || !(*node)->fresh())
                return {};
            const auto &part = **node;
            if (part.portion->start == part.portion->end)
                continue;
            if (!result.is_empty())
                result.push_str("\n"_str);
            result.push_str(part.provider->text(part.target(), *part.portion).as_str());
        }
        return result;
    }
    void open_menu(Point point, const String &selected, const SelectionMenuInfo &info) const {
        if (info.action)
            (*info.action)(point, selected);
        else if (options.on_context)
            (*options.on_context)(point, selected, info.link);
    }
    auto grip(SelectionEndpoint endpoint) const -> Option<Point> {
        if (endpoint.node != id || !portion)
            return None();
        auto box = caret(endpoint.position);
        if (!box)
            return None();
        return Some(Point { box->x, endpoint.position == portion->start ? box->y + 5 : box->y + box->height - 5 });
    }
    auto presentation() const -> SelectionPresentation {
        SelectionPresentation result;
        if (!fresh())
            return result;
        result.highlight = options.highlight;
        result.range = all_selected() ? extent() : portion;
        if (group().handles_ && portion) {
            result.start_handle = grip(group().selection_.anchor);
            result.end_handle = grip(group().selection_.cursor);
        }
        return result;
    }
    auto near_grip(Point local, SelectionEndpoint endpoint) const -> bool {
        if (auto point = grip(endpoint)) {
            const auto dx = point->x - local.x, dy = point->y - local.y;
            return dx * dx + dy * dy <= 14 * 14;
        }
        return false;
    }
    void hold(const compose::LongPressEvent &event) {
        if (pointer || !extent())
            return;
        const auto snapshot = session->input().snapshot();
        if (!snapshot || !snapshot->get(id))
            return;
        auto transform = snapshot->local_to_surface(id);
        if (!transform || !transform->inverse())
            return;
        auto local = snapshot->get(id)->content_position(transform->inverse()->map(event.position));
        if (!local)
            return;
        auto at = hit(*local);
        if (!at)
            return;
        claim();
        (void)session->input().request_focus(Some(UiId(id)), FocusDirection::Enter, FocusOrigin::Pointer);
        begin_press(event.pointer, event.position);
        group().handles_ = true;
        menu = *at;
        pressed_link = None();
        expand(*at, true);
    }

    void expand(Position at, bool word) {
        if (!valid(at))
            return;
        auto range = provider->expand(target(), at, word);
        if (range)
            select(range->start, range->end);
        else
            select(at, at);
    }
    void feedback(bool ok) {
        if (options.on_copy)
            (*options.on_copy)(ok);
    }
    void handle(EventContext &context, const RoutedEvent &event);
    auto attach(compose::BehaviorContext &context, rstd::rc::Weak<ReadSelection> receiver) -> compose::ComposeResult<compose::EffectLease>;
};
struct SelectionRegistrar::Placed {
    Rc<ReadSelection> node;
    Point origin;
    Transform inverse;
    Size size;
};
auto SelectionRegistrar::ordered(const ReadSelection &owner) const -> Vec<Placed> {
    Vec<Placed> result;
    auto snapshot = owner.session->input().snapshot();
    if (!snapshot)
        return result;
    for (const auto [_, registration] : nodes.iter()) {
        auto node = registration->upgrade();
        if (!node || !owner.same_region(**node) || !(*node)->fresh())
            continue;
        auto key = (*node)->id;
        auto visual = snapshot->get(key);
        if (!visual || !visual->enabled || !visual->hit_test_visible || !visual->properties.visible || !visual->properties.opacity ||
            !visual->layer_content_visible)
            continue;
        auto transform = snapshot->content_to_surface(key);
        if (!transform)
            continue;
        auto inverse = transform->inverse();
        if (!inverse)
            continue;
        auto size = visual->content_geometry.size;
        if (size.width <= 0 || size.height <= 0)
            continue;
        result.push(Placed { node.unwrap(), transform->map({}), *inverse, size });
    }
    rstd::slice_::sort_unstable_by(result.as_mut_slice().as_mut_ref(), [](const Placed &a, const Placed &b) {
        if (a.origin.y != b.origin.y)
            return a.origin.y < b.origin.y;
        if (a.origin.x != b.origin.x)
            return a.origin.x < b.origin.x;
        return a.node->id.slot < b.node->id.slot;
    });
    return result;
}
struct Part {
    ReadSelection *node;
    SelectionRange range;
};
void ReadSelection::apply(SelectionEndpoint anchor, SelectionEndpoint cursor, Vec<Placed> nodes) {
    auto first = nodes.len(), last = nodes.len();
    for (usize i {}; i < nodes.len(); ++i) {
        if (nodes[i].node->id == anchor.node)
            first = i;
        if (nodes[i].node->id == cursor.node)
            last = i;
    }
    if (first == nodes.len() || last == nodes.len() || !nodes[first].node->valid(anchor.position) ||
        !nodes[last].node->valid(cursor.position))
        return;
    auto start = anchor.position, end = cursor.position;
    if (first > last || (first == last && nodes[first].node->before(end, start))) {
        rstd::swap(first, last);
        rstd::swap(start, end);
    }
    Vec<Part> parts;
    for (auto i = first; i <= last; ++i) {
        auto node = nodes[i].node.get();
        auto full = node->extent();
        if (!full)
            continue;
        parts.push(Part { node, { i == first ? start : full->start, i == last ? end : full->end } });
    }
    for (const auto &part : parts)
        part.node->retained = true;
    for (const auto &entry : group().parts_) {
        if (auto ref = entry.upgrade(); ref && !(*ref)->retained) {
            ref->get()->portion = None();
            ref->get()->invalidate();
        }
    }
    group().parts_.clear();
    group().selection_ = { anchor, cursor };
    for (const auto &part : parts) {
        auto &node = *part.node;
        node.retained = false;
        group().parts_.push(node.weak.clone());
        if (!node.portion || *node.portion != part.range || group().handles_) {
            node.portion = Some(SelectionRange(part.range));
            node.invalidate();
        }
    }
}
void ReadSelection::select(Position a, Position b) {
    apply({ id, a }, { id, b }, group().registrar_.ordered(*this));
}
void ReadSelection::select_all() {
    if (options.region.get() && options.region_text) {
        if (auto range = extent())
            group().selection_ = { { id, range->start }, { id, range->end }, true };
        group().whole_ = Some((*options.region_text)());
        invalidate_region();
        return;
    }
    auto nodes = group().registrar_.ordered(*this);
    Option<SelectionEndpoint> first, last;
    for (const auto &placed : nodes) {
        if (auto range = placed.node->extent()) {
            if (!first)
                first = Some(SelectionEndpoint { placed.node->id, range->start });
            last = Some(SelectionEndpoint { placed.node->id, range->end });
        }
    }
    if (first && last)
        apply(*first, *last, rstd::move(nodes));
}
auto ReadSelection::drag(Point surface) -> bool {
    if (!owner())
        return false;
    auto nodes = group().registrar_.ordered(*this);
    Option<SelectionEndpoint> endpoint;
    Scalar distance {};
    for (const auto &candidate : nodes) {
        auto local = candidate.inverse.map(surface);
        const auto dx = local.x < 0 ? -local.x : local.x > candidate.size.width ? local.x - candidate.size.width
                                                                                : 0;
        const auto dy = local.y < 0 ? -local.y : local.y > candidate.size.height ? local.y - candidate.size.height
                                                                                 : 0;
        const auto cost = dx * dx + dy * dy;
        if (endpoint && cost >= distance)
            continue;
        if (auto at = candidate.node->hit(local)) {
            endpoint = Some(SelectionEndpoint { candidate.node->id, *at });
            distance = cost;
            if (!cost)
                break;
        }
    }
    if (!endpoint || *endpoint == group().selection_.cursor)
        return false;
    apply(group().selection_.anchor, *endpoint, rstd::move(nodes));
    return true;
}

auto SelectionRegistrar::lookup(UiId id) const -> Option<Rc<ReadSelection>> {
    if (auto entry = nodes.get(id))
        return (*entry)->upgrade();
    return None();
}
void SelectionRegistrar::remove(const ReadSelection &node) {
    if (auto registered = lookup(node.id); !registered || registered->get() == &node)
        (void)nodes.remove(node.id);
}
}
namespace vui {
auto SelectionGroup::owns(const SelectionRegion &region) const -> bool {
    auto owner = current_.upgrade();
    return owner && (*owner)->options.region.get() == &region;
}
void SelectionGroup::clear() {
    if (auto owner = current_.upgrade())
        owner->get()->reset();
    current_ = {};
}
auto SelectionGroup::selected() const -> bool {
    if (!whole_ && selection_.anchor == selection_.cursor)
        return false;
    auto owner = current_.upgrade();
    if (!owner || !(*owner)->fresh())
        return false;
    for (const auto &entry : parts_) {
        auto ref = entry.upgrade();
        if (!ref || !(*ref)->fresh())
            return false;
    }
    return true;
}
auto SelectionGroup::state() const -> Option<SelectionState> {
    if (!selected())
        return None();
    return Some(SelectionState(selection_));
}
auto SelectionGroup::selected_text() const -> Option<String> {
    auto owner = current_.upgrade();
    if (!owner || !selected())
        return None();
    return Some((*owner)->text());
}
auto SelectionGroup::presentation(UiId id) const -> SelectionPresentation {
    if (auto ref = registrar_.lookup(id))
        return (*ref)->presentation();
    return {};
}
auto SelectionGroup::retain_for_menu(const SelectionRegion &region) -> Option<String> {
    auto owner = current_.upgrade();
    if (!owner || (*owner)->options.region.get() != &region || !selected())
        return None();
    owner->get()->keeping_selection = true;
    return Some((*owner)->text());
}
auto SelectionGroup::select_paragraph() -> bool {
    auto owner = current_.upgrade();
    if (!owner || !(*owner)->fresh() || !(*owner)->extent())
        return false;
    owner->get()->clear_whole();
    owner->get()->expand((*owner)->menu, false);
    return selected();
}
}
namespace vui::selection_detail {
void ReadSelection::handle(EventContext &context, const RoutedEvent &event) {
    if (event.phase != RoutePhase::Target)
        return;
    const auto &input = event.input;
    auto &anchor = group().selection_.anchor;
    auto &cursor = group().selection_.cursor;
    auto &handles = group().handles_;
    if (input.type == EventType::ClipboardWriteResult && pending && pending->id == input.clipboard_request) {
        auto copy = rstd::exchange(pending, None<PendingCopy>()).unwrap();
        if (copy.complete)
            (*copy.complete)(!input.clipboard_error);
        return;
    }
    if (input.type == EventType::PointerDown && input.button == PointerButton::Secondary && options.region.get()) {
        // A release-triggered menu must not lose its selection during the press.
        auto current = options.group->current_.upgrade();
        if (current && (*current)->active() && (*current)->options.region.get() == options.region.get())
            context.retain_focus_on_pointer_press();
    }
    if (input.type == EventType::FocusGained)
        keeping_selection = false;
    if (input.type == EventType::FocusLost && !keeping_selection)
        reset();
    if (input.type == EventType::KeyDown && input.key == Key::A && !input.modifiers.alt &&
        (input.modifiers.control || input.modifiers.meta)) {
        auto range = extent();
        if (!range)
            return;
        claim();
        select_all();
        context.prevent_default();
        context.stop_propagation();
        return;
    }
    if (input.type == EventType::KeyDown && active() && (input.key == Key::C || input.key == Key::Escape)) {
        if (input.key == Key::Escape)
            reset();
        else if ((input.modifiers.control || input.modifiers.meta) && input.key == Key::C) {
            auto value = text();
            auto request = context.request_clipboard_write(value.as_str());
            pending = None();
            if (request && request->result.is_pending())
                pending = Some(PendingCopy { request->id, options.on_copy });
            else
                feedback(request.is_ok());
        } else
            return;
        context.prevent_default();
        context.stop_propagation();
        return;
    }
    if (auto request = context.context_menu_request()) {
        auto range = extent();
        if (!range)
            return;
        Point local = context.content_position().unwrap_or(request->local);
        auto position = request->position;
        auto at = request->keyboard ? Some(Position(cursor.node == id && valid(cursor.position) ? cursor.position : range->start)) : hit(local, !options.region.get());
        if (request->keyboard) {
            if (auto box = caret(*at)) {
                local = { box->x, box->y + box->height };
                position = request->window_position(local);
            }
        }
        auto info = provider->menu(target(), local, request->keyboard, context.focused_text_link());
        if (info.anchor)
            position = request->window_position(*info.anchor);
        if (!info.action && (!options.on_context || (!at && info.link.is_empty())))
            return;
        auto retained = options.region.get() ? options.group.get()->retain_for_menu(*options.region) : None<String>();
        if (!retained) {
            menu = at.unwrap_or(Position(range->start));
            if (!owner() || (!request->keyboard && (!portion || before(menu, portion->start) || !before(menu, portion->end))))
                claim();
            keeping_selection = true;
            if (!request->keyboard)
                (void)context.focus();
        }
        context.retain_focus_on_pointer_press();
        context.prevent_default();
        context.stop_propagation();
        open_menu(position, retained ? retained.unwrap() : text(), info);
        return;
    }
    PointerKey key { input.device, input.pointer };
    if (input.type == EventType::PointerDown && input.pointer_kind == PointerKind::Touch && handles && portion && group().selected()) {
        auto local = context.content_position().unwrap_or(event.local);
        const bool first = near_grip(local, anchor);
        if (!first && !near_grip(local, cursor)) {
            group().clear();
            return;
        }
        if (pointer || context.capture_pointer(PointerCaptureMode::Exclusive).is_err())
            return;
        claim(true);
        if (first)
            rstd::swap(anchor, cursor);
        begin_press(key, input.position);
        (void)context.focus();
    } else if (input.type == EventType::PointerDown && input.button == PointerButton::Primary && input.pointer_kind == PointerKind::Mouse) {
        auto at = hit(context.content_position().unwrap_or(event.local));
        if (!at || context.capture_pointer(PointerCaptureMode::Exclusive).is_err())
            return;
        auto previous = options.group->current_.upgrade();
        const bool extending = input.modifiers.shift && previous && same_region(**previous) && (*previous)->fresh() && (*previous)->portion;
        claim(extending);
        if (handles)
            clear_parts();
        handles = false;
        (void)context.focus();
        begin_press(key, input.position);
        auto now = input.sample_time.nanoseconds;
        auto dx = event.local.x - last_click_local.x, dy = event.local.y - last_click_local.y;
        clicks = last_click_time && now >= last_click_time && now - last_click_time < 450000000 && dx * dx + dy * dy < 25 ? clicks % 3 + 1 : 1;
        last_click_time = now;
        last_click_local = event.local;
        pressed_link = None();
        if (extending)
            apply(anchor, { id, *at }, group().registrar_.ordered(*this));
        else if (clicks > 1)
            expand(*at, clicks == 2);
        else {
            select(*at, *at);
            if (auto *visual = context.visual(id))
                pressed_link = visual->text_link_at(event.local);
        }
    } else if (pointer && key == *pointer) {
        if (input.type == EventType::PointerMove || input.type == EventType::PointerUp) {
            // Measure motion on the surface even if the text scrolls under the pointer.
            auto dx = input.position.x - drag_position.x, dy = input.position.y - drag_position.y;
            if (dragging || dx * dx + dy * dy >= 16) {
                dragging = true;
                drag(input.position);
                drag_position = input.position;
                queue_scroll();
            }
            if (input.type == EventType::PointerUp) {
                pointer = None();
                scrolling = None();
                (void)context.release_pointer();
                if (handles) {
                    auto info = provider->menu(target(), context.content_position().unwrap_or(event.local), false, None());
                    if (dragging)
                        info.link = {};
                    if (options.on_context || info.action) {
                        keeping_selection = true;
                        open_menu(input.position, text(), info);
                    }
                } else if (!dragging && pressed_link && context.hit_within()) {
                    if (auto *visual = context.visual(id); visual && visual->text_link_at(event.local) == pressed_link)
                        (void)context.activate_text_link(*pressed_link);
                }
                pressed_link = None();
            }
        } else if (input.type == EventType::PointerCancel || input.type == EventType::CaptureLost) {
            pointer = None();
            scrolling = None();
            pressed_link = None();
            return;
        } else
            return;
    } else
        return;
    invalidate();
    context.prevent_default();
    context.stop_propagation();
}
}
namespace rstd {
template <>
struct Impl<vui::Behavior, vui::selection_detail::ReadSelection> : ImplBase<vui::selection_detail::ReadSelection> {
    void handle(vui::EventContext &ctx, const vui::RoutedEvent &event) { self().handle(ctx, event); }
};
template <>
struct Impl<vui::Paint, vui::selection_detail::ReadSelection> : ImplBase<vui::selection_detail::ReadSelection> {
    auto paint(vui::PaintContext &context) -> Result<empty, vui::UiError> {
        self().painter(self().target(), context, self().presentation());
        return Ok(empty {});
    }
};
}
namespace vui::selection_detail {
auto ReadSelection::attach(compose::BehaviorContext &context, rstd::rc::Weak<ReadSelection> receiver) -> compose::ComposeResult<compose::EffectLease> {
    weak = receiver.clone();
    id = context.target();
    session = &context.session();
    if (auto bind = bind_hold(context); !bind)
        return Err(bind.unwrap_err());
    auto detach = [receiver] {
        if (auto node = receiver.upgrade()) {
            node->get()->touch_hold.close();
            node->get()->release();
            node->get()->session = nullptr;
        }
    };
    revision = provider->revision(target());
    subscribe();
    if (!painter)
        return Ok(compose::EffectLease(detach));
    auto binding = context.document().bind_paint(id, receiver.clone(), PaintPasses::TextBackgroundAndContent);
    if (!binding) {
        detach();
        return Err(compose::ComposeError(compose::ComposeStage::Effect, Some(binding.unwrap_err())));
    }
    return Ok(compose::EffectLease([a = binding.unwrap(), detach]() mutable {
        a.disconnect();
        detach();
    }));
}
struct SelectionBehavior {
    using Node = ReadSelection;
    ReadSelectionOptions options;

    Rc<dyn<Selectable>> provider;
    SelectionPainter painter;
    auto create() const -> compose::ComposeResult<Node> { return Ok(Node { options, provider.clone(), painter }); }
    auto update(Node &node, compose::BehaviorContext &context) const -> compose::ComposeResult<empty> {
        const auto revision = provider->revision({ context.document(), context.target() });
        const bool changed = node.options.group.get() != options.group.get() || node.options.region.get() != options.region.get() || node.revision != revision;
        if (changed) {
            node.release();
            node.last_click_time = 0;
            node.menu = {};
        }
        const bool repaint = node.options.highlight != options.highlight;
        node.options = options;
        node.provider = provider.clone();
        node.revision = revision;
        if (node.session) {
            if (changed)
                node.subscribe();
            if (repaint || changed)
                node.invalidate();
            if (changed)
                rstd_try(node.bind_hold(context));
        }
        return Ok(empty {});
    }
};
}
namespace vui::compose {
namespace {
auto selectable(Element element, ReadSelectionOptions options, Rc<dyn<Selectable>> provider, selection_detail::SelectionPainter painter) -> Element {
    if (!options.group.get())
        options.group = rstd::rc::make_rc<SelectionGroup>();
    auto result = rstd::move(element).hit_self(true).behavior(selection_detail::SelectionBehavior { rstd::move(options), rstd::move(provider), painter });
    return with_pointer_cursors(focusable(rstd::move(result)), { Some(CursorShape::Text), Some(CursorShape::Text) });
}
}
auto with_selection(Element element, ReadSelectionOptions options, Rc<dyn<Selectable>> provider) -> Element {
    return selectable(rstd::move(element), rstd::move(options), rstd::move(provider), nullptr);
}
auto selectable_text(UiTextValue value, const ReadSelectionOptions &options, source_location source) -> Element {
    auto semantics = SemanticsProperties { .role = SemanticsRole::Text, .label = String::make(value.text()), .merge_descendants = true };
    auto provider = rstd::rc::make_rc_in<dyn<Selectable>>(vui::memory_allocator(vui::MemoryKind::Composition), selection_detail::PlainText {});
    return with_semantics(selectable(text(rstd::move(value), source), options, rstd::move(provider), selection_detail::PlainText::paint), rstd::move(semantics));
}
}
