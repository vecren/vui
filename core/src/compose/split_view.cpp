module vui.compose;
import :split_view;
using namespace rstd::prelude;
using rstd::rc::Rc;

namespace vui::compose {
namespace {
auto effect_error(ControlError failure) -> ComposeError {
    ComposeError error(ComposeStage::Effect, failure.ui);
    error.input = failure.input;
    return error;
}

struct ExpansionInputs {
    Option<bool> leading, trailing;
};

struct SplitElement {
    SplitViewOptions options;
    auto operator==(const SplitElement &) const -> bool = default;

    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        auto expansion = context.runtime<ExpansionInputs>([]() -> ComposeResult<Rc<ExpansionInputs>> {
            return Ok(rstd::rc::make_rc<ExpansionInputs>());
        });
        if (!expansion)
            return Err(expansion.unwrap_err());
        auto node = previous ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Stack, style);
        context.style(node, style);
        auto parts = rstd::rc::make_rc<SplitViewParts>();
        context.on_prepared([node, parts](UiDocument::PreparedEdit &edit) mutable -> ComposeResult<empty> {
            auto children = edit.children(node);
            if (children.len() != usize(3))
                return Err(ComposeError(ComposeStage::Prepare, Some(UiError::MissingChild)));
            *parts.get() = { children[usize(0)], children[usize(1)], Some(UiId(children[usize(2)])) };
            return Ok(empty {});
        });
        context.on_commit([target = context.target(), parts, first = context.first_activation(), options = options,
                           expansion = expansion.unwrap()](CommittedContext &committed) mutable -> ComposeResult<empty> {
            auto id = committed.resolve(target);
            if (!id)
                return Err(id.unwrap_err());
            auto &session = committed.session();
            auto &ui = session.document();
            auto configured = first ? SplitView::attach(session, *id, *parts, options.layout)
                                    : SplitView::configure(ui, *id, options.layout);
            if (!configured)
                return Err(effect_error(configured.unwrap_err()));
            auto anchors = SplitView::set_collapse_anchors(ui, *id, options.collapse_anchors, options.transition);
            if (!anchors)
                return Err(effect_error(anchors.unwrap_err()));
            auto cursor = SplitView::set_divider_cursors(ui, *id, options.divider_cursors);
            if (!cursor)
                return Err(effect_error(cursor.unwrap_err()));
            auto spring = first ? None<SpringSpec>() : options.transition;
            auto sync = [&](SplitSide side, bool expanded, bool anchor, Option<bool> &previous) -> ComposeResult<empty> {
                if (anchor && !first && previous == Some(bool(expanded)))
                    return Ok(empty {});
                auto changed = SplitView::set_expanded(ui, *id, side, expanded, spring);
                if (!changed)
                    return Err(effect_error(changed.unwrap_err()));
                previous = Some(bool(expanded));
                return Ok(empty {});
            };
            auto leading = sync(SplitSide::Leading, options.leading_expanded, options.collapse_anchors.leading,
                                expansion.get()->leading);
            if (!leading)
                return leading;
            return sync(SplitSide::Trailing, options.trailing_expanded, options.collapse_anchors.trailing,
                        expansion.get()->trailing);
        });
        return Ok(node);
    }
};

auto host(Element content, source_location source) -> Element {
    return stack(elements({ stack(elements({ rstd::move(content) }), source).hit_self(false) }), source).hit_self(false);
}
} // namespace

auto split_view(Element leading, Element trailing, Option<Element> divider, SplitViewOptions options,
                source_location source) -> Element {
    const auto has_divider = divider.is_some();
    Vec<Element> contents;
    if (has_divider)
        contents.push(rstd::move(divider).unwrap().hit_test_visible(false));
    auto slot = stack(rstd::move(contents), source).hit_test_visible(has_divider);
    return element(SplitElement { options },
                   elements({ host(rstd::move(leading), source), host(rstd::move(trailing), source), rstd::move(slot) }),
                   source);
}
} // namespace vui::compose
