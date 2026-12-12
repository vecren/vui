module vui.compose;
import :lazy_state;
import :lifecycle;
import :runtime;
using namespace rstd::prelude;

namespace vui::compose {
namespace {
template <class T>
auto same_entries(const Rc<const Vec<T>> &a, const Rc<const Vec<T>> &b) -> bool {
    if (a.get() == b.get())
        return true;
    if (!a || !b || a->len() != b->len())
        return false;
    for (usize i {}; i < a->len(); ++i)
        if ((*a)[i] != (*b)[i])
            return false;
    return true;
}

auto same_layout(const LazyLayoutInfo &a, const LazyLayoutInfo &b) -> bool {
    if (a.first_visible_index != b.first_visible_index || a.first_visible_offset != b.first_visible_offset ||
        a.item_count != b.item_count || a.materialized_count != b.materialized_count ||
        a.viewport_size != b.viewport_size || a.before_content_padding != b.before_content_padding ||
        a.after_content_padding != b.after_content_padding || a.reverse_layout != b.reverse_layout ||
        a.can_scroll_forward != b.can_scroll_forward || a.can_scroll_backward != b.can_scroll_backward ||
        a.prefetched_count != b.prefetched_count || a.retained_slot_count != b.retained_slot_count ||
        a.line_count_hint != b.line_count_hint || a.line_count_upper_bound != b.line_count_upper_bound ||
        a.distance_to_shortest_lane_end != b.distance_to_shortest_lane_end)
        return false;
    return same_entries(a.visible, b.visible) && same_entries(a.range_observations, b.range_observations);
}

auto scroll_availability(const LazyLayoutInfo &info) -> LazyScrollAvailability {
    return { info.can_scroll_forward, info.can_scroll_backward };
}

auto ui_error(state::StateError error) -> UiError {
    if (error == state::StateError::Capacity)
        return UiError::Limit;
    if (error == state::StateError::Reentrant || error == state::StateError::WrongThread)
        return UiError::Routing;
    return UiError::InvalidValue;
}

auto prepare_observation(LazyStateData &data) -> Result<empty, state::StateError> {
    if (data.observation)
        return Ok(empty {});
    auto observation = rstd::rc::make_rc<LazyStateObservation>();
    auto initialized = state::ObservationBatch::begin(observation.get()->graph.view());
    if (initialized.is_err())
        return Err(initialized.unwrap_err());
    auto batch = rstd::move(initialized).unwrap();
    auto layout = batch.cell(data.info, same_layout);
    if (layout.is_err())
        return Err(layout.unwrap_err());
    auto index = batch.cell(data.info.first_visible_index);
    if (index.is_err())
        return Err(index.unwrap_err());
    auto availability = batch.cell(scroll_availability(data.info));
    if (availability.is_err())
        return Err(availability.unwrap_err());
    observation.get()->layout = Some(layout.unwrap());
    observation.get()->first_index = Some(index.unwrap());
    observation.get()->availability = Some(availability.unwrap());
    batch.publish();
    data.observation = rstd::move(observation);
    return Ok(empty {});
}
}

auto LazyRangeInfo::near_end(Index remaining_items) const -> bool {
    return last_visible_index && *last_visible_index < item_count &&
           item_count - 1 - *last_visible_index <= remaining_items;
}

auto LazyLayoutInfo::range(const Key &key) const & -> const LazyRangeInfo * {
    if (!range_observations)
        return nullptr;
    for (const auto &range : *range_observations)
        if (range.key == key)
            return &range.info;
    return nullptr;
}

auto LazyLayoutInfo::near_end(Index remaining_lines) const -> bool {
    if (!visible || viewport_size.width <= 0 || viewport_size.height <= 0)
        return false;
    if (!item_count)
        return true;
    if (!can_scroll_forward && line_count_hint == line_count_upper_bound)
        return true;
    if (visible->is_empty() || !line_count_upper_bound)
        return false;
    Index last_line {};
    for (const auto &item : *visible)
        last_line = rstd::cmp::max(last_line, item.line);
    const auto last_possible_line = line_count_upper_bound - 1;
    return last_line >= last_possible_line || last_possible_line - last_line <= remaining_lines;
}

auto LazyState::layout_info_value() const -> Result<state::Value<LazyLayoutInfo>, state::StateError> {
    auto data = data_.clone();
    auto prepared = prepare_observation(*data.get());
    if (prepared.is_err())
        return Err(prepared.unwrap_err());
    return Ok(data->observation->layout->value());
}

auto LazyState::first_visible_index_value() const -> Result<state::Value<Index>, state::StateError> {
    auto data = data_.clone();
    auto prepared = prepare_observation(*data.get());
    if (prepared.is_err())
        return Err(prepared.unwrap_err());
    return Ok(data->observation->first_index->value());
}

auto LazyState::scroll_availability_value() const
    -> Result<state::Value<LazyScrollAvailability>, state::StateError> {
    auto data = data_.clone();
    auto prepared = prepare_observation(*data.get());
    if (prepared.is_err())
        return Err(prepared.unwrap_err());
    return Ok(data->observation->availability->value());
}

auto LazyState::scroll_anchor() const -> Option<LazyScrollAnchor> {
    const auto &anchor = data_->pending_anchor ? data_->pending_anchor : data_->anchor;
    if (!anchor)
        return None();
    return Some(LazyScrollAnchor { anchor->index, anchor->key ? Some(Key(*anchor->key)) : None<Key>(), anchor->offset });
}

auto LazyStateData::publish_layout(LazyLayoutInfo next, Option<LazyAnchor> next_anchor, bool restored)
    -> Result<empty, UiError> {
    const bool valid_anchor = next_anchor && next.viewport_size.width > 0 && next.viewport_size.height > 0;
    const auto apply_anchor = [&] {
        if (valid_anchor) {
            anchor = rstd::move(next_anchor);
            if (restored)
                pending_anchor = None();
        }
    };
    if (!observation) {
        apply_anchor();
        info = rstd::move(next);
        layout_current = true;
        return Ok(empty {});
    }
    if (same_layout(info, next)) {
        apply_anchor();
        layout_current = true;
        return Ok(empty {});
    }
    auto started = state::begin_update(observation->graph.view());
    if (started.is_err())
        return Err(ui_error(started.unwrap_err()));
    auto update = started.unwrap();
    auto layout = update.set(*observation->layout, LazyLayoutInfo(next));
    if (layout.is_err())
        return Err(ui_error(layout.unwrap_err()));
    if (info.first_visible_index != next.first_visible_index) {
        auto written = update.set(*observation->first_index, next.first_visible_index);
        if (written.is_err())
            return Err(ui_error(written.unwrap_err()));
    }
    auto availability = scroll_availability(next);
    if (availability != scroll_availability(info)) {
        auto written = update.set(*observation->availability, rstd::move(availability));
        if (written.is_err())
            return Err(ui_error(written.unwrap_err()));
    }
    auto previous_anchor = valid_anchor ? rstd::move(anchor) : None<LazyAnchor>();
    auto previous_pending = valid_anchor && restored ? rstd::move(pending_anchor) : None<LazyAnchor>();
    apply_anchor();
    auto previous = rstd::exchange(info, rstd::move(next));
    const auto was_current = rstd::exchange(layout_current, true);
    auto committed = update.commit();
    if (committed.is_err()) {
        if (valid_anchor)
            anchor = rstd::move(previous_anchor);
        if (valid_anchor && restored)
            pending_anchor = rstd::move(previous_pending);
        info = rstd::move(previous);
        layout_current = was_current;
        return Err(ui_error(committed.unwrap_err()));
    }
    return Ok(empty {});
}

auto LazyState::pin_item(Index index) -> Result<LazyItemPin, UiError> {
    if (!data_->pin)
        return Err(UiError::InvalidId);
    return (**data_.get()->pin)(index);
}

auto LazyState::forget_item_state(const Key &key) -> Result<empty, UiError> {
    if (!data_->forget_item_state)
        return Err(UiError::InvalidId);
    (**data_.get()->forget_item_state)(key);
    return Ok(empty {});
}

auto LazyStateData::request(Index index, Scalar offset, Serial duration, LazyScrollAlignment alignment)
    -> Result<empty, UiError> {
    if (!finite(offset) || (alignment != LazyScrollAlignment::Start && alignment != LazyScrollAlignment::Center))
        return Err(UiError::InvalidValue);
    pending_anchor = None();
    requested = Some(index);
    request_offset = offset;
    request_duration = duration;
    request_alignment = alignment;
    ++request_revision;
    scroll_status = LazyScrollStatus::Requested;
    if (wake)
        (**wake)();
    return Ok(empty {});
}

auto LazyState::restore(LazyScrollPosition position) -> Result<LazyState, UiError> {
    LazyState state;
    auto request = state.request_scroll_to_item(position.index, position.offset);
    if (request.is_err())
        return Err(request.unwrap_err());
    auto data = LazyStateAccess::share(state);
    data.get()->info.first_visible_index = position.index;
    data.get()->info.first_visible_offset = position.offset;
    return Ok(rstd::move(state));
}

auto LazyState::restore_anchor(LazyScrollAnchor anchor) -> Result<LazyState, UiError> {
    if (!finite(anchor.offset))
        return Err(UiError::InvalidValue);
    LazyState state;
    state.data_.get()->info.first_visible_index = anchor.index;
    state.data_.get()->info.first_visible_offset = rstd::cmp::max(Scalar(0), anchor.offset);
    state.data_.get()->pending_anchor = Some(rstd::move(anchor));
    return Ok(rstd::move(state));
}

struct LazySavedState {
    using Snapshot = Option<LazyScrollAnchor>;

    static auto capture(const LazyState &state) -> Snapshot { return state.scroll_anchor(); }

    static auto restore(const Snapshot *saved) -> ComposeResult<LazyState> {
        if (!saved || !*saved)
            return Ok(LazyState {});
        const auto &anchor = **saved;
        auto state =
            LazyState::restore_anchor({ anchor.index, anchor.key ? Some(Key(*anchor.key)) : None<Key>(), anchor.offset });
        if (state.is_err())
            return Err(ComposeError(ComposeStage::State, Some(state.unwrap_err())));
        return Ok(state.unwrap());
    }

    static auto open(CompositionContext &context, Key key) -> ComposeResult<Remembered<LazyState>> {
        return context.remember_saved<LazyState, Snapshot, capture>(rstd::move(key), restore);
    }
};

auto remember_saveable_lazy_state(Key key, CallSite site) -> LazyState {
    auto *context = compiler::context(site);
    auto state = require(LazySavedState::open(*context, context->slot(rstd::move(key))), site.source);
    return *require(state.get(), site.source);
}
} // namespace vui::compose
