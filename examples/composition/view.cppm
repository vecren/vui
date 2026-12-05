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
    auto measure(ModifierMeasureContext &context, LayoutConstraints constraints)
        -> Result<Size, UiError> {
        return context.measure_content(constraints);
    }
    auto arrange(ModifierArrangeContext &context, Size size) -> Result<empty, UiError> {
        auto value = state::read(active);
        if (value.is_err())
            return Err(UiError::LayoutFailed);
        return context.place_content({
            { 0, 0, size.width, size.height },
            size,
            { 1, 0, 0, 1, value.unwrap().value() ? Scalar(4) : Scalar(), 0 },
        });
    }
    auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
        auto content = context.draw_content();
        if (content.is_err())
            return content;
        auto value = state::read(active);
        if (value.is_err())
            return Err(UiError::PaintFailed);
        auto &paint = context.paint();
        auto size = paint.size();
        paint.canvas().rect(
            { 18, size.height - 8, size.width - 36, 3 },
            value.unwrap().value() ? theme::accent : theme::tint,
            1.5);
        return Ok(empty {});
    }
};
struct PhaseDecorationDescriptor {
    using Node = PhaseDecoration;
    state::Value<bool> active;
    auto create() const -> cx::ComposeResult<Node> {
        return Ok(Node { active });
    }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<cx::ModifierChange> {
        node.active = active;
        return Ok(cx::ModifierChange::Layout);
    }
};

auto card(cx::Element value, cx::NodeRef target) -> cx::Element {
    return rstd::move(value).width(234).height(158).max_height(158).reference(rstd::move(target));
}

struct Arrangement {
    bool reversed {}, show_last { true };
    auto operator==(const Arrangement &) const -> bool = default;
};

auto action_label(ref<str> value, Color color = theme::ink) -> cx::Element {
    return cx::with_semantics(
        theme::button_label(value, color),
        { .role = SemanticsRole::Text, .label = String::make(value) });
}

[[vui::compose]]
auto Screen() -> cx::Element {
    auto phase = cx::state(false);
    auto theme_choice = cx::state(false);
    auto theme_value = cx::read(theme_choice);
    auto accent = theme_value.value() ? Color::from_srgba8(117, 76, 157).unwrap() : theme::accent;
    auto dialog_shown = cx::state(false);
    auto dialog_value = cx::read(dialog_shown);
    auto moving_saved = cx::remember<cx::MovableContent>([] {
        return MakeMovingBadge();
    });
    auto moving = moving_saved.get();
    if (moving.is_err())
        vui::compose::fail(moving.unwrap_err());
    auto moved = cx::state(false);
    auto move_value = cx::read(moved);
    bool is_moved = move_value.value();
    auto order = cx::state(Arrangement {});

    return cx::provide(
        { theme::local_accent.provides(accent) },
        [phase,
         theme_choice,
         accent,
         dialog_shown,
         moved,
         order,
         is_moved,
         moving = *moving.unwrap(),
         is_dialog_shown = dialog_value.value()]() -> cx::Element {
            const auto arrangement = cx::read(order);
            auto repeated = cx::row([&](cx::Children &children) {
                                for (int id = 1; id <= 2; ++id) {
                                    const auto group = cx::group(cx::Key { Serial(id) });
                                    auto target = cx::node();
                                    children.add(
                                        cx::Stack { card(Counter(id, target), target) }
                                            .behavior(cx::Key { 90 }, PhaseDecorationDescriptor { phase.value() }));
                                }
                            })
                                .gap(16);
            auto keyed = cx::row([&](cx::Children &children) {
                             for (int position = 0; position < 3; ++position) {
                                 const auto id = arrangement->reversed ? 5 - position : 3 + position;
                                 if (id != 5 || arrangement->show_last) {
                                     const auto group = cx::group(cx::Key { Serial(id) });
                                     auto target = cx::node();
                                     children.add(card(Counter(id, target), target));
                                 }
                             }
                         })
                             .gap(16);
            auto reverse_button = cx::button(
                                      action_label("Reverse"_str, theme::surface),
                                      [order] {
                                          return order.update([](Arrangement next) {
                                              next.reversed = !next.reversed;
                                              return next;
                                          });
                                      },
                                      theme::button_style(true))
                                      .width(112)
                                      .height(36);
            auto toggle_button = cx::button(
                                     action_label(arrangement->show_last ? "Hide 05"_str : "Show 05"_str),
                                     [order] {
                                         return order.update([](Arrangement next) {
                                             next.show_last = !next.show_last;
                                             return next;
                                         });
                                     },
                                     theme::button_style())
                                     .width(112)
                                     .height(36);
            auto phase_button = cx::button(
                                    theme::button_label("Shift"_str),
                                    [phase] {
                                        return phase.update([](bool current) {
                                            return !current;
                                        });
                                    },
                                    theme::button_style())
                                    .style(NodeStyleBuilder {}.width(80).height(34).build());
            auto theme_button = cx::button(
                                    theme::button_label("Accent"_str),
                                    [theme_choice] {
                                        return theme_choice.update([](bool current) {
                                            return !current;
                                        });
                                    },
                                    theme::button_style())
                                    .style(NodeStyleBuilder {}.width(80).height(34).build());
            auto appearance = cx::Column {
                label("Appearance"_str, 12, theme::muted),
                cx::native(LayoutKind::Leaf).style(examples::block(172, 40, accent, 8)),
                cx::Row { rstd::move(phase_button), rstd::move(theme_button) }.gap(12),
            }
                                  .style(examples::block(234, 158, theme::surface, 12))
                                  .gap(9)
                                  .padding(18);
            auto mobile = moving();
            auto destinations = cx::Row {
                cx::stack([&](cx::Children &children) {
                    if (!is_moved)
                        children.add(mobile);
                })
                    .style(examples::block(144, 52, theme::canvas, 8))
                    .padding(8)
                    .key(cx::Key { 1 }),
                cx::column([&](cx::Children &children) {
                    if (is_moved)
                        children.add(mobile);
                })
                    .style(examples::block(144, 52, theme::canvas, 8))
                    .padding(8)
                    .key(cx::Key { 2 }),
            }
                                    .gap(16);
            auto move_button = cx::button(
                                   theme::button_label("Move"_str),
                                   [moved] {
                                       return moved.update([](bool current) {
                                           return !current;
                                       });
                                   },
                                   theme::button_style())
                                   .style(NodeStyleBuilder {}.width(112).height(36).build());
            auto open = cx::button(
                            theme::button_label("Open dialog"_str),
                            [dialog_shown] {
                                return dialog_shown.set(true);
                            },
                            theme::button_style())
                            .style(
                                NodeStyleBuilder {}
                                    .width(124)
                                    .height(36)
                                    .vertical(Alignment::Center)
                                    .build());
            Vec<cx::Element> overlays;
            if (is_dialog_shown) {
                auto close = cx::button(
                                 theme::button_label("Close"_str, theme::surface),
                                 [dialog_shown] {
                                     return dialog_shown.set(false);
                                 },
                                 theme::button_style(true))
                                 .style(NodeStyleBuilder {}.width(112).height(36).build());
                auto panel = cx::Column {
                    theme::label("Dialog"_str, 22, theme::ink, true),
                    rstd::move(close),
                }
                                 .style(examples::block(320, 152, theme::surface, 12))
                                 .padding(24)
                                 .gap(24);
                overlays.push(cx::dialog(rstd::move(panel), [dialog_shown](PopupCloseReason) {
                    return dialog_shown.set(false);
                }));
            }
            auto body = cx::Column {
                cx::Row { Title("vui composition"_Str).width(598), rstd::move(open) }.gap(12),
                cx::Row { rstd::move(repeated), rstd::move(appearance) }.gap(16),
                cx::Column {
                    cx::Row {
                        theme::label("Reorder"_str, 18, theme::ink, true)
                            .width(486)
                            .align_y(Alignment::Center),
                        rstd::move(reverse_button),
                        rstd::move(toggle_button),
                    }
                        .gap(12),
                    rstd::move(keyed),
                }
                    .gap(10),
                cx::Column {
                    cx::Row {
                        theme::label("Movable content"_str, 18, theme::ink, true)
                            .style(
                                NodeStyleBuilder {}
                                    .width(570)
                                    .vertical(Alignment::Center)
                                    .hit_test_visible(false)
                                    .build()),
                        rstd::move(move_button),
                    }
                        .gap(12),
                    rstd::move(destinations),
                }
                    .style(examples::block(734, 140, theme::surface, 12))
                    .padding(20)
                    .gap(12),
            }
                            .style(NodeStyleBuilder {}.width(800).height(720).build())
                            .gap(24)
                            .padding(32);
            return cx::popup_host(rstd::move(body), rstd::move(overlays));
        });
}
} // namespace composition_example
