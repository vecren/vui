module;
#include <rstd/macro.hpp>

module vui.compose;
import :range_slider;
import :slider;
import :runtime;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;
using rstd::cmp::max;
using rstd::cmp::min;

namespace vui::compose {
namespace {
auto extent(SliderAxis axis, Size size) -> Scalar {
    return axis == SliderAxis::Horizontal ? size.width : size.height;
}

auto cross_extent(SliderAxis axis, Size size) -> Scalar {
    return axis == SliderAxis::Horizontal ? size.height : size.width;
}

auto rect(SliderAxis axis, Scalar main, Scalar cross, Scalar main_size, Scalar cross_size) -> Rect {
    return axis == SliderAxis::Horizontal ? Rect { main, cross, main_size, cross_size }
                                          : Rect { cross, main, cross_size, main_size };
}

struct RangeSliderLayout {
    UiDocument &document;
    SliderAxis axis;

    auto measure(LayoutMeasureContext &context, LayoutConstraints constraints) -> Result<Size, UiError> {
        if (context.child_count() != usize(3))
            return Err(UiError::MissingChild);
        LayoutConstraints track_limits { constraints.max_width, constraints.max_height };
        const auto start = rstd_try(context.measure_child(usize(1), track_limits));
        const auto end = rstd_try(context.measure_child(usize(2), track_limits));
        const auto handle = max(extent(axis, start), extent(axis, end));
        auto &limit = axis == SliderAxis::Horizontal ? track_limits.max_width : track_limits.max_height;
        if (limit)
            limit = Some(max(Scalar(0), *limit - handle));
        (axis == SliderAxis::Horizontal ? track_limits.min_width : track_limits.min_height) =
            max(Scalar(0), (axis == SliderAxis::Horizontal ? constraints.min_width : constraints.min_height) - handle);
        const auto track = rstd_try(context.measure_child(usize(0), track_limits));
        const auto main = extent(axis, track) + handle;
        const auto cross = max(cross_extent(axis, track), max(cross_extent(axis, start), cross_extent(axis, end)));
        return Ok(axis == SliderAxis::Horizontal ? Size { main, cross } : Size { cross, main });
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        const auto state = document.state<RangeSliderState>(context.node_id());
        if (!state)
            return Err(UiError::InvalidId);
        const auto track = rstd_try(context.desired_child(usize(0)));
        const auto start = rstd_try(context.desired_child(usize(1)));
        const auto end = rstd_try(context.desired_child(usize(2)));
        const auto main = extent(axis, size), cross = cross_extent(axis, size);
        const auto inset = min(main, max(extent(axis, start), extent(axis, end))) / 2;
        const auto travel = main - 2 * inset;
        const auto track_cross = min(cross, cross_extent(axis, track));
        const auto track_rect = rect(axis, inset, (cross - track_cross) / 2, travel, track_cross);
        rstd_try(context.place_child(usize(0), { track_rect, track, {} }));
        const auto state_ratios = state->status().ratios;
        const auto reversed = state->options().reversed;
        auto place = [&](usize index, Size desired, Scalar ratio) -> Result<empty, UiError> {
            const auto width = min(main, extent(axis, desired));
            const auto height = min(cross, cross_extent(axis, desired));
            const auto center = inset + (reversed ? 1 - ratio : ratio) * travel;
            const auto box = rect(axis, center - width / 2, (cross - height) / 2, width, height);
            return context.place_child(index, { box, { box.width, box.height }, {} });
        };
        rstd_try(place(usize(1), start, state_ratios.start));
        return place(usize(2), end, state_ratios.end);
    }
};

struct RangeSliderThumbElement {
    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        style.focusable = true;
        auto node = previous ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Stack, style);
        if (auto before = context.previous_style()) {
            before->focusable = true;
            context.edit().style(node, NodeStylePatch::difference(*before, style));
        }
        if (!previous)
            context.edit().state(node, RangeSliderThumbState {});
        context.behavior<RangeSliderThumbState>(node);
        return Ok(node);
    }
};

struct RangeSliderCallback {
    Option<Action<void(SliderRange)>> changed;
    SliderInteractionBindings interaction;
    rstd::rc::Weak<ComposeSignal> signal;
    Binding binding;

    void emit(SliderRange value) {
        auto owner = signal.upgrade();
        if (owner && !owner->get()->closed && changed)
            (*changed)(value);
    }
};

struct RangeSliderElement {
    SliderRange value;
    Action<void(SliderRange)> changed;
    SliderOptions options;
    SliderInteractionCallbacks interaction;
    String label;

    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        if (!value.valid(options))
            return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
        auto state = previous ? context.document().state<RangeSliderState>(*previous) : nullptr;
        if (previous && !state)
            return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidId)));
        auto slot = rstd_try(context.runtime<RangeSliderCallback>(
            []() -> ComposeResult<Rc<RangeSliderCallback>> {
                return Ok(rstd::rc::make_rc<RangeSliderCallback>());
            }));
        auto node = previous ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Custom, style);
        context.style(node, style);
        if (!state)
            context.edit().state(node, RangeSliderState(context.session(), options, label.as_str(), value));
        if (!state || state->options().axis != options.axis)
            context.edit().layout(node, RangeSliderLayout { context.document(), options.axis });
        auto parts = rstd::rc::make_rc<RangeSliderParts>();
        context.on_prepared([node, parts](UiDocument::PreparedEdit &edit) mutable -> ComposeResult<empty> {
            auto children = edit.children(node);
            if (children.len() != usize(3))
                return Err(ComposeError(ComposeStage::Prepare, Some(UiError::MissingChild)));
            *parts.get() = { children[usize(0)], children[usize(1)], children[usize(2)] };
            return Ok(empty {});
        });
        context.behavior<RangeSliderState>(node);
        auto target = context.target();
        context.on_commit([target, slot, parts, value = value, options = options, label = label.clone(), changed = changed, interaction = interaction.clone(), signal = context.signal()](CommittedContext &committed) mutable
                              -> ComposeResult<empty> {
            const auto id = rstd_try(committed.resolve(target));
            auto &ui = committed.session().document();
            auto state = ui.state<RangeSliderState>(id);
            if (!state)
                return Err(ComposeError(ComposeStage::Effect, Some(UiError::InvalidId)));
            rstd_try(state->configure(options, label.as_str(), value, *parts),
                     Err(ComposeError(ComposeStage::Effect, Some(_e))));
            rstd_try(slot.get()->interaction.configure<RangeSlider>(ui, id, slot.downgrade(), rstd::move(interaction)),
                     Err(ComposeError(ComposeStage::Effect, Some(_e))));
            slot.get()->signal = signal;
            slot.get()->changed = Some(rstd::move(changed));
            return Ok(empty {});
        });
        context.on_mount([target, slot](CommittedContext &committed) mutable -> ComposeResult<EffectLease> {
            const auto id = rstd_try(committed.resolve(target));
            auto &ui = committed.session().document();
            auto state = ui.state<RangeSliderState>(id);
            if (!state)
                return Err(ComposeError(ComposeStage::Effect, Some(UiError::InvalidId)));
            rstd_try(state->connect(id), [&](ControlError failure) {
                auto error = ComposeError(ComposeStage::Effect, failure.ui);
                error.input = failure.input;
                return Err(rstd::move(error));
            }(_e));
            auto weak = slot.downgrade();
            auto binding = rstd_try(state->on_changed(ui, [weak](SliderRange range) {
                if (auto receiver = weak.upgrade())
                    receiver->get()->emit(range);
            }),
                                    Err(ComposeError(ComposeStage::Effect, _e.ui)));
            slot.get()->binding = rstd::move(binding);
            return Ok(EffectLease([weak] {
                if (auto receiver = weak.upgrade()) {
                    receiver->get()->binding.disconnect();
                    receiver->get()->interaction.disconnect();
                }
            }));
        });
        return Ok(node);
    }
};
}

auto range_slider(Element track, Element start_thumb, Element end_thumb, SliderRange value,
                  Action<void(SliderRange)> changed, SliderOptions options, ref<str> label,
                  rstd::source_location source) -> Element {
    return range_slider(rstd::move(track), rstd::move(start_thumb), rstd::move(end_thumb), value, rstd::move(changed), options, label, {}, source);
}

auto range_slider(Element track, Element start_thumb, Element end_thumb, SliderRange value,
                  Action<void(SliderRange)> changed, SliderOptions options, ref<str> label,
                  SliderInteractionCallbacks interaction,
                  rstd::source_location source) -> Element {
    auto start = element(RangeSliderThumbElement {}, elements({ rstd::move(start_thumb) }), source)
                     .key(Key { "range-start"_str });
    auto end = element(RangeSliderThumbElement {}, elements({ rstd::move(end_thumb) }), source)
                   .key(Key { "range-end"_str });
    return element(RangeSliderElement { value, rstd::move(changed), options, rstd::move(interaction), String::make(label) },
                   elements({ rstd::move(track), rstd::move(start), rstd::move(end) }),
                   source);
}
}
