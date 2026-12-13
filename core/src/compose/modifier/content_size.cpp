module vui.compose;
import :modifier.content_size;
import :modifier.value;
import :modifier.node;
import :types;
import vui;

using namespace rstd::prelude;
using rstd::cmp::max;
using rstd::cmp::min;
using rstd::rc::Weak;

namespace vui::compose {
namespace {
struct ContentSizeNode {
    ContentSizeAnimation animation;
    UiSession *session {};
    UiId host;
    MotionId driver;
    Weak<ContentSizeNode> receiver;
    LayoutConstraints constraints;
    Size displayed, from, target;
    Option<Serial> start;
    Serial generation {};
    bool measured {};

    auto attach(BehaviorContext &, Weak<ContentSizeNode>) -> ComposeResult<EffectLease>;

    void reset() {
        ++generation;
        start = None();
        measured = false;
    }

    auto measure(ModifierMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        auto content = context.measure_content(limits);
        if (!content || context.measuring_intrinsics())
            return content;

        const auto next = *content;
        const auto resize = constraints != limits ||
                            (animation.axis == SizeAnimationAxis::Vertical && target.width != next.width) ||
                            (animation.axis == SizeAnimationAxis::Horizontal && target.height != next.height);
        constraints = limits;
        if (!session || !measured || !animation.enabled || !animation.duration_ns ||
            (animation.snap_on_constraints_change && resize)) {
            reset();
            measured = true;
            displayed = target = next;
        } else if (target != next) {
            ++generation;
            target = next;
            if (animation.axis == SizeAnimationAxis::Vertical)
                displayed.width = target.width;
            if (animation.axis == SizeAnimationAxis::Horizontal)
                displayed.height = target.height;
            from = displayed;
            start = session->document().animation_sample_time();
            if (from == target || !start || session->motion().request(driver).is_err()) {
                displayed = target;
                start = None();
            }
        }
        displayed.width = max(limits.min_width, min(displayed.width, limits.max_width.unwrap_or(displayed.width)));
        displayed.height = max(limits.min_height, min(displayed.height, limits.max_height.unwrap_or(displayed.height)));
        return Ok(Size(displayed));
    }

    auto arrange(ModifierArrangeContext &context, Size size) -> Result<empty, UiError> {
        if (animation.clip) {
            auto clipped = context.clip_content({ true, Shape::rectangle({ 0, 0, size.width, size.height }) });
            if (!clipped)
                return clipped;
        }
        if (!start)
            return context.place_content({ { 0, 0, size.width, size.height }, size, {} });
        auto content = context.desired_content();
        if (animation.axis == SizeAnimationAxis::Vertical)
            content.width = size.width;
        if (animation.axis == SizeAnimationAxis::Horizontal)
            content.height = size.height;
        const auto fraction = animation.alignment == Alignment::End      ? Scalar(1)
                              : animation.alignment == Alignment::Center ? Scalar(.5)
                                                                         : Scalar(0);
        const auto x = (size.width - content.width) * fraction;
        const auto y = (size.height - content.height) * fraction;
        return context.place_content({ { x, y, content.width, content.height }, content, {} });
    }

    auto sample(MotionContext &clock) -> Result<MotionStatus, MotionError> {
        if (!session || !start)
            return Ok(MotionStatus::Idle);
        const auto now = clock.now_ns();
        const auto elapsed = now >= *start ? now - *start : Serial(0);
        const bool done = elapsed >= animation.duration_ns;
        Size next = target;
        if (!done) {
            const auto t = Scalar(elapsed) / Scalar(animation.duration_ns);
            const auto fraction = animation.easing ? animation.easing(t) : t;
            next = { from.width + (target.width - from.width) * fraction,
                     from.height + (target.height - from.height) * fraction };
            if (!next.valid())
                return Err(MotionError::InvalidValue);
        }
        if (done || displayed != next) {
            displayed = next;
            if (!session->document().invalidate_layout(host))
                return Err(MotionError::Unavailable);
        }
        if (!done) {
            auto frame = clock.request_frame();
            if (!frame)
                return Err(frame.unwrap_err());
            return Ok(MotionStatus::Running);
        }
        start = None();
        if (animation.on_finished) {
            auto queued = session->defer_after_input([weak = receiver.clone(), ticket = generation] {
                auto live = weak.upgrade();
                if (!live || live->get()->generation != ticket)
                    return false;
                const auto &node = *live->get();
                if (node.animation.on_finished)
                    (*node.animation.on_finished)(node.from, node.target);
                return true;
            });
            if (!queued)
                return Err(MotionError::Limit);
        }
        return Ok(MotionStatus::Idle);
    }
};
}
}

namespace rstd {
template <>
struct Impl<vui::LayoutModifier, vui::compose::ContentSizeNode> : ImplBase<vui::compose::ContentSizeNode> {
    auto measure(vui::ModifierMeasureContext &context, vui::LayoutConstraints limits)
        -> Result<vui::Size, vui::UiError> {
        return self().measure(context, limits);
    }
    auto arrange(vui::ModifierArrangeContext &context, vui::Size size) -> Result<empty, vui::UiError> {
        return self().arrange(context, size);
    }
};

template <>
struct Impl<vui::MotionDriver, vui::compose::ContentSizeNode> : ImplBase<vui::compose::ContentSizeNode> {
    auto sample(vui::MotionContext &context, vui::FrameTiming) -> Result<vui::MotionStatus, vui::MotionError> {
        return self().sample(context);
    }
};
}

namespace vui::compose {
namespace {
auto ContentSizeNode::attach(BehaviorContext &context, Weak<ContentSizeNode> weak) -> ComposeResult<EffectLease> {
    auto registration = context.session().motion().bind(weak.clone(), { .notify_end = false });
    if (!registration)
        return Err(ComposeError(ComposeStage::Effect, Some(UiError::Limit)));
    session = &context.session();
    host = context.target();
    driver = registration->id;
    receiver = weak.clone();
    return Ok(EffectLease([weak = rstd::move(weak), binding = rstd::move(registration.unwrap().binding)]() mutable {
        binding.disconnect();
        if (auto live = weak.upgrade()) {
            live->get()->reset();
            live->get()->session = nullptr;
        }
    }));
}

struct AnimateContentSize {
    using Node = ContentSizeNode;
    ContentSizeAnimation animation;

    auto eq(const AnimateContentSize &other) const -> bool { return animation == other.animation; }
    auto ne(const AnimateContentSize &other) const -> bool { return !eq(other); }
    auto create() const -> ComposeResult<Node> { return Ok(Node { .animation = animation }); }
    auto update(Node &node, BehaviorContext &) const -> ComposeResult<empty> {
        if (node.animation.axis != animation.axis || !animation.enabled || !animation.duration_ns)
            node.reset();
        node.animation = animation;
        return Ok(empty {});
    }
};
}

auto Modifier::animate_content_size() const & -> Modifier { return clone().animate_content_size({}); }
auto Modifier::animate_content_size() && -> Modifier { return rstd::move(*this).animate_content_size({}); }

auto Modifier::animate_content_size(ContentSizeAnimation animation) const & -> Modifier {
    return clone().animate_content_size(rstd::move(animation));
}
auto Modifier::animate_content_size(ContentSizeAnimation animation) && -> Modifier {
    if (unsigned(animation.axis) > unsigned(SizeAnimationAxis::Vertical) ||
        !valid_alignment(animation.alignment) || animation.alignment == Alignment::Stretch)
        fail(ComposeError(ComposeStage::Evaluation, Some(UiError::InvalidValue)));
    return rstd::move(*this).then(AnimateContentSize { rstd::move(animation) });
}
}
