export module vui.examples.composition.view;
import vui.compose;
import vui.examples;
import vui.examples.composition.counter;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace composition_example {
using namespace vui;
namespace cx = vui::compose;

struct PhaseDecoration {
    state::Value<bool> active;
    auto measure(ModifierMeasureContext &context, LayoutConstraints constraints) -> Result<Size, UiError> {
        return context.measure_content(constraints);
    }
    auto arrange(ModifierArrangeContext &context, Size size) -> Result<empty, UiError> {
        auto value = state::read(active);
        if (value.is_err()) return Err(UiError::LayoutFailed);
        return context.place_content({{0, 0, size.width, size.height}, size,
            {1, 0, 0, 1, value.unwrap().value() ? Scalar(4) : Scalar(), 0}});
    }
    auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
        auto content = context.draw_content();
        if (content.is_err()) return content;
        auto value = state::read(active);
        if (value.is_err()) return Err(UiError::PaintFailed);
        auto &paint = context.paint();
        auto size = paint.size();
        paint.canvas().rect({18, size.height - 8, size.width - 36, 3},
            value.unwrap().value() ? theme::accent : theme::tint, 1.5);
        return Ok(empty{});
    }
};
struct PhaseDecorationDescriptor {
    using State = PhaseDecoration;
    state::Value<bool> active;
    auto create() const -> State { return {active}; }
    void update(State &state, cx::BehaviorContext &) const { state.active = active; }
};

auto card(cx::Element value, cx::NodeRef target) -> cx::Element {
    return rstd::move(value).style(NodeStyleBuilder{}.width(234).height(158)
        .background(theme::surface).radius(12).build()).gap(9).padding(18).reference(rstd::move(target));
}

[[vui::compose]]
auto Screen() -> cx::Element {
    auto phase_state = cx::state(false);
    auto phase = phase_state;
    auto theme_state = cx::state(false);
    auto theme_choice = theme_state;
    auto theme_value = cx::read(theme_choice.value());
    auto accent = theme_value.value() ? Color::from_srgba8(117, 76, 157).unwrap() : theme::accent;
    auto dialog_state = cx::state(false);
    auto dialog_shown = dialog_state;
    auto dialog_value = cx::read(dialog_shown.value());
    auto moving_saved = cx::remember<cx::MovableContent>([] { return MakeMovingBadge(); });
    auto moving = moving_saved.get();
    if (moving.is_err())
        vui::compose::fail(moving.unwrap_err());
    auto move_state = cx::state(false);
    auto moved = move_state;
    auto move_value = cx::read(moved.value());
    bool is_moved = move_value.value();
    auto saved_order = cx::state(false);
    auto order = saved_order;
    auto saved_shown = cx::state(true);
    auto shown = saved_shown;
    auto reverse = cx::read(order.value());
    bool reversed = reverse.value();
    auto visible = cx::read(shown.value());
    bool is_visible = visible.value();

    auto content = cx::Content{[phase, theme_choice, accent, dialog_shown, moved, order, shown, is_moved, reversed,
                                is_visible, moving = *moving.unwrap(),
                                is_dialog_shown = dialog_value.value()]() -> cx::Element {
        Vec<cx::Element> repeated;
        for (int id = 1; id <= 2; ++id) {
            auto saved = cx::node(cx::Key{Serial(id)});
            auto target = saved;
            repeated.push(cx::Stack{card(Counter(id, target), target)}.behavior(
                cx::Key{90}, PhaseDecorationDescriptor{phase.value()}));
        }
        Vec<cx::Element> keyed;
        for (int position = 0; position < 3; ++position) {
            auto id = reversed ? 5 - position : 3 + position;
            if (id == 5 && !is_visible)
                continue;
            auto group = cx::group(cx::Key{Serial(id)});
            auto saved = cx::node();
            auto target = saved;
            auto item = Counter(id, target);
            keyed.push(card(item.key(cx::Key{Serial(id)}), target));
        }
        auto reverse_button = cx::button(theme::button_label("Reverse"_str, theme::surface), [order] {
            return order.update([](bool current) { return !current; });
        }, theme::button_style(true)).style(NodeStyleBuilder{}.width(112).height(36).build());
        auto toggle_button = cx::button(theme::button_label(is_visible ? "Hide 05"_str : "Show 05"_str), [shown] {
            return shown.update([](bool current) { return !current; });
        }, theme::button_style()).style(NodeStyleBuilder{}.width(112).height(36).build());
        auto phase_button = cx::button(theme::button_label("Shift"_str), [phase] {
            return phase.update([](bool current) { return !current; });
        }, theme::button_style()).style(NodeStyleBuilder{}.width(80).height(34).build());
        auto theme_button = cx::button(theme::button_label("Accent"_str), [theme_choice] {
            return theme_choice.update([](bool current) { return !current; });
        }, theme::button_style()).style(NodeStyleBuilder{}.width(80).height(34).build());
        auto appearance = cx::Column{label("Appearance"_str, 12, theme::muted),
                                     cx::native(LayoutKind::Leaf).style(examples::block(172, 40, accent, 8)),
                                     cx::Row{rstd::move(phase_button), rstd::move(theme_button)}.gap(12)}
                              .style(examples::block(234, 158, theme::surface, 12))
                              .gap(9)
                              .padding(18);
        auto mobile = moving();
        auto destinations =
            cx::Row{
                cx::Stack{is_moved ? cx::fragment() : mobile}
                    .style(examples::block(144, 52, theme::canvas, 8))
                    .padding(8)
                    .key(cx::Key{1}),
                cx::Column{is_moved ? mobile : cx::fragment()}
                    .style(examples::block(144, 52, theme::canvas, 8))
                    .padding(8)
                    .key(cx::Key{2}),
            }
                .gap(16);
        auto move_button = cx::button(theme::button_label("Move"_str), [moved] {
            return moved.update([](bool current) { return !current; });
        }, theme::button_style()).style(NodeStyleBuilder{}.width(112).height(36).build());
        auto open = cx::button(theme::button_label("Open dialog"_str), [dialog_shown] { return dialog_shown.set(true); },
            theme::button_style()).style(NodeStyleBuilder{}.width(124).height(36).vertical(Alignment::Center).build());
        Vec<cx::Element> overlays;
        if (is_dialog_shown) {
            auto close = cx::button(theme::button_label("Close"_str, theme::surface),
                [dialog_shown] { return dialog_shown.set(false); }, theme::button_style(true))
                .style(NodeStyleBuilder{}.width(112).height(36).build());
            auto panel = cx::Column{theme::label("Dialog"_str, 22, theme::ink, true), rstd::move(close)}
                             .style(examples::block(320, 152, theme::surface, 12))
                             .padding(24)
                             .gap(24);
            overlays.push(cx::dialog(rstd::move(panel), [dialog_shown](PopupCloseReason) { return dialog_shown.set(false); }));
        }
        auto section_style = NodeStyleBuilder{}.width(486).vertical(Alignment::Center).hit_test_visible(false).build();
        auto body =
            cx::Column{
                cx::Row{Title("vui composition"_Str).style(NodeStyleBuilder{}.width(598).build()), rstd::move(open)}
                    .gap(12),
                cx::Row{cx::Row{rstd::move(repeated)}.gap(16), rstd::move(appearance)}.gap(16),
                cx::Column{cx::Row{theme::label("Reorder"_str, 18, theme::ink, true).style(section_style),
                                   rstd::move(reverse_button), rstd::move(toggle_button)}
                               .gap(12),
                           cx::Row{rstd::move(keyed)}.gap(16)}
                    .gap(10),
                cx::Column{cx::Row{theme::label("Movable content"_str, 18, theme::ink, true)
                                       .style(NodeStyleBuilder{}
                                                  .width(570)
                                                  .vertical(Alignment::Center)
                                                  .hit_test_visible(false)
                                                  .build()),
                                   rstd::move(move_button)}
                               .gap(12),
                           rstd::move(destinations)}
                    .style(examples::block(734, 140, theme::surface, 12))
                    .padding(20)
                    .gap(12),
            }
                .style(NodeStyleBuilder{}.width(800).height(720).build())
                .gap(24)
                .padding(32);
        return cx::popup_host(rstd::move(body), rstd::move(overlays));
    }};
    return cx::provide({theme::local_accent.provides(accent)}, rstd::move(content));
}
} // namespace composition_example
