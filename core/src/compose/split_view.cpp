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

struct SplitElement {
    SplitViewOptions options;
    auto operator==(const SplitElement &) const -> bool = default;

    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        auto node = previous ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Stack, style);
        context.style(node, style);
        auto parts = rstd::rc::make_rc<SplitViewParts>();
        context.on_prepared([node, parts](UiDocument::PreparedEdit &edit) mutable -> ComposeResult<empty> {
            auto children = edit.children(node);
            if (children.len() != usize(3))
                return Err(ComposeError(ComposeStage::Prepare, Some(UiError::MissingChild)));
            *parts.get() = {children[usize(0)], children[usize(1)], Some(UiId(children[usize(2)]))};
            return Ok(empty{});
        });
        context.on_commit([target = context.target(), parts, first = context.first_activation(),
                           options = options](CommittedContext &committed) -> ComposeResult<empty> {
            auto id = committed.resolve(target);
            if (!id)
                return Err(id.unwrap_err());
            auto &session = committed.session();
            auto &ui = session.document();
            auto configured = first ? SplitView::attach(session, *id, *parts, options.layout)
                                    : SplitView::configure(ui, *id, options.layout);
            if (!configured)
                return Err(effect_error(configured.unwrap_err()));
            auto cursor = SplitView::set_divider_cursors(ui, *id, options.divider_cursors);
            if (!cursor)
                return Err(effect_error(cursor.unwrap_err()));
            auto spring = first ? None<SpringSpec>() : options.transition;
            auto leading = SplitView::set_expanded(ui, *id, SplitSide::Leading, options.leading_expanded, spring);
            if (!leading)
                return Err(effect_error(leading.unwrap_err()));
            auto trailing = SplitView::set_expanded(ui, *id, SplitSide::Trailing, options.trailing_expanded, spring);
            return trailing ? ComposeResult<empty>(Ok(empty{})) : Err(effect_error(trailing.unwrap_err()));
        });
        return Ok(node);
    }
};

auto host(Element content, source_location source) -> Element {
    return stack(elements({stack(elements({rstd::move(content)}), source).hit_self(false)}), source).hit_self(false);
}
} // namespace

auto split_view(Element leading, Element trailing, Option<Element> divider, SplitViewOptions options,
                source_location source) -> Element {
    const auto has_divider = divider.is_some();
    Vec<Element> contents;
    if (has_divider)
        contents.push(rstd::move(divider).unwrap().hit_test_visible(false));
    auto slot = stack(rstd::move(contents), source).hit_test_visible(has_divider);
    return element(SplitElement{options},
                   elements({host(rstd::move(leading), source), host(rstd::move(trailing), source), rstd::move(slot)}),
                   source);
}
} // namespace vui::compose
