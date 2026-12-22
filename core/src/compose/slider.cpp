module vui.compose;
import :slider;
import :callables;
using namespace rstd::prelude;
using rstd::rc::Rc;

namespace vui::compose {
namespace {
struct SliderLayout {
    UiDocument &document;
    SliderAxis axis;

    auto measure(LayoutMeasureContext &context, LayoutConstraints constraints) -> Result<Size, UiError> {
        if (context.child_count() != usize(2))
            return Err(UiError::MissingChild);
        LayoutConstraints available { constraints.max_width, constraints.max_height };
        auto thumb = context.measure_child(usize(1), available);
        if (thumb.is_err())
            return Err(thumb.unwrap_err());

        if (axis == SliderAxis::Horizontal && available.max_width)
            available.max_width = Some(rstd::cmp::max(Scalar(0), *available.max_width - thumb->width));
        if (axis == SliderAxis::Vertical && available.max_height)
            available.max_height = Some(rstd::cmp::max(Scalar(0), *available.max_height - thumb->height));
        if (axis == SliderAxis::Horizontal)
            available.min_width = rstd::cmp::max(Scalar(0), constraints.min_width - thumb->width);
        else
            available.min_height = rstd::cmp::max(Scalar(0), constraints.min_height - thumb->height);
        auto track = context.measure_child(usize(0), available);
        if (track.is_err())
            return Err(track.unwrap_err());
        if (axis == SliderAxis::Horizontal)
            return Ok(Size { track->width + thumb->width, rstd::cmp::max(track->height, thumb->height) });
        return Ok(Size { rstd::cmp::max(track->width, thumb->width), track->height + thumb->height });
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        auto state = document.state<SliderState>(context.node_id());
        if (!state)
            return Err(UiError::InvalidValue);
        auto track = context.desired_child(usize(0));
        if (track.is_err())
            return Err(track.unwrap_err());
        auto thumb = context.desired_child(usize(1));
        if (thumb.is_err())
            return Err(thumb.unwrap_err());
        const auto ratio = state->status().ratio;
        const auto position = state->options().reversed ? 1 - ratio : ratio;

        const Size handle { rstd::min(thumb->width, size.width), rstd::min(thumb->height, size.height) };
        Rect track_slot, thumb_slot;
        if (axis == SliderAxis::Horizontal) {
            const auto travel = size.width - handle.width;
            const auto track_height = rstd::min(track->height, size.height);
            track_slot = { handle.width / 2, (size.height - track_height) / 2, travel, track_height };
            thumb_slot = { position * travel, (size.height - handle.height) / 2, handle.width, handle.height };
        } else {
            const auto travel = size.height - handle.height;
            const auto track_width = rstd::min(track->width, size.width);
            track_slot = { (size.width - track_width) / 2, handle.height / 2, track_width, travel };
            thumb_slot = { (size.width - handle.width) / 2, position * travel, handle.width, handle.height };
        }
        auto placed = context.place_child(usize(0), { track_slot, { track->width, track->height }, {} });
        if (placed.is_err())
            return placed;
        placed = context.place_child(usize(1), { thumb_slot, handle, {} });
        if (placed.is_err())
            return placed;
        state->layout_parts({ context.child_id(usize(0)).unwrap(), context.child_id(usize(1)).unwrap() });
        return Ok(empty {});
    }
};

struct SliderCallback {
    OptionalAction<SliderChangeAction::Signature> changed;
    SliderInteractionBindings interaction;
    rstd::rc::Weak<ComposeSignal> signal;
    Binding binding;
    UiId id;
    rstd::source_location source;
    Serial revision {};

    void emit(Scalar value) {
        auto owner = signal.upgrade();
        if (owner.is_none() || owner->get()->closed || !changed)
            return;
        auto result = (*changed)(value);
        if (result.is_err()) {
            auto error = result.unwrap_err();
            error.stage = ComposeStage::Action;
            error.node = Some(UiId(id));
            if (!error.source.line())
                error.source = source;
            owner->get()->report(rstd::move(error), Some(Serial(revision)));
        }
    }
};

struct SliderElement {
    Scalar value;
    SliderChangeAction changed;
    SliderOptions options;
    SliderInteractionCallbacks interaction;
    String label;

    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        if (!options.valid() || !finite(value) || value < options.minimum || value > options.maximum)
            return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
        auto state = previous.is_some() ? context.document().state<SliderState>(*previous) : nullptr;
        if (previous.is_some() && !state)
            return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidId)));
        auto runtime = context.runtime<SliderCallback>(
            []() -> ComposeResult<Rc<SliderCallback>> {
                return Ok(rstd::rc::make_rc<SliderCallback>());
            });
        if (runtime.is_err())
            return Err(runtime.unwrap_err());
        auto slot = runtime.unwrap();

        style.focusable = true;
        auto node =
            previous.is_some() ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Custom, style);
        if (auto before = context.previous_style(); before.is_some()) {
            before->focusable = true;
            context.edit().style(node, NodeStylePatch::difference(*before, style));
        }
        if (!state)
            context.edit().state(node, SliderState(context.session(), options, label.as_str(), value));
        if (!state || state->options().axis != options.axis)
            context.edit().layout(node, SliderLayout { context.document(), options.axis });
        context.on_prepared([node](UiDocument::PreparedEdit &edit) -> ComposeResult<empty> {
            if (edit.children(node).len() != usize(2))
                return Err(ComposeError(ComposeStage::Prepare, Some(UiError::MissingChild)));
            return Ok(empty {});
        });
        context.behavior<SliderState>(node);

        auto target = context.target();
        context.on_commit([target, slot, value = value, options = options, label = label.clone(), changed = changed, interaction = interaction.clone(), signal = context.signal(), source = context.source()](CommittedContext &committed) mutable -> ComposeResult<empty> {
            auto id = committed.resolve(target);
            if (id.is_err())
                return Err(id.unwrap_err());
            auto &ui = committed.session().document();
            auto state = ui.state<SliderState>(*id);
            if (!state)
                return Err(ComposeError(ComposeStage::Effect, Some(UiError::InvalidId)));
            auto configured = state->configure(options, label.as_str(), value);
            if (configured.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(configured.unwrap_err())));
            auto observed = slot.get()->interaction.configure<Slider>(ui, *id, slot.downgrade(), rstd::move(interaction));
            if (observed.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(observed.unwrap_err())));
            slot.get()->id = *id;
            slot.get()->source = source;
            slot.get()->signal = signal;
            slot.get()->changed = rstd::move(changed);
            auto owner = signal.upgrade();
            if (owner.is_some())
                slot.get()->revision = owner->get()->committed_revision;
            return Ok(empty {});
        });
        context.on_mount([target, slot](CommittedContext &committed) mutable -> ComposeResult<EffectLease> {
            auto id = committed.resolve(target);
            if (id.is_err())
                return Err(id.unwrap_err());
            auto &ui = committed.session().document();
            auto state = ui.state<SliderState>(*id);
            if (!state)
                return Err(ComposeError(ComposeStage::Effect, Some(UiError::InvalidId)));
            auto connected = state->connect(*id);
            if (connected.is_err()) {
                auto failure = connected.unwrap_err();
                auto error = ComposeError(ComposeStage::Effect, failure.ui);
                error.input = failure.input;
                return Err(rstd::move(error));
            }
            auto weak = slot.downgrade();
            auto binding = state->on_changed(ui, [weak](Scalar value) {
                auto receiver = weak.upgrade();
                if (receiver.is_some())
                    receiver->get()->emit(value);
            });
            if (binding.is_err())
                return Err(ComposeError(ComposeStage::Effect, binding.unwrap_err().ui));
            slot.get()->binding = binding.unwrap();
            return Ok(EffectLease([weak] {
                auto receiver = weak.upgrade();
                if (receiver.is_some()) {
                    receiver->get()->binding.disconnect();
                    receiver->get()->interaction.disconnect();
                }
            }));
        });
        return Ok(node);
    }
};
} // namespace

auto slider(Element track, Element thumb, Scalar value, SliderChangeAction changed, SliderOptions options,
            ref<str> label, SliderInteractionCallbacks interaction, rstd::source_location source) -> Element {
    Vec<Element> children;
    children.push(rstd::move(track));
    children.push(rstd::move(thumb));
    return element(SliderElement { value, rstd::move(changed), options, rstd::move(interaction), String::make(label) },
                   rstd::move(children),
                   source);
}
} // namespace vui::compose
