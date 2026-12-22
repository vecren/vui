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
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node.active = active;
        return Ok(empty {});
    }
};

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
    const auto accent = theme_choice.get() ? Color::from_srgba8(117, 76, 157).unwrap() : theme::accent;
    auto dialog_shown = cx::state(false);
    const bool is_dialog_shown = dialog_shown.get();
    auto moving = cx::remember([] {
        return MakeMovingBadge();
    });
    auto moved = cx::state(false);
    const bool is_moved = moved.get();
    auto order = cx::state(Arrangement {});

    return cx::provide(
        { theme::local_accent.provides(accent) },
        [phase, theme_choice, accent, dialog_shown, moved, order, is_moved, moving, is_dialog_shown]() -> cx::Element {
            const auto arrangement = order.get();
            auto repeated = cx::row({ .gap = 16 }, [&](cx::Children &children) {
                for (int id = 1; id <= 2; ++id) {
                    const auto group = cx::group(cx::Key { Serial(id) });
                    auto target = cx::node();
                    children.add(
                        cx::Stack { Counter(id, target, cx::Modifier {}.size(234, 158)) }
                            .behavior(PhaseDecorationDescriptor { phase.value() }));
                }
            });
            auto keyed = cx::row({ .gap = 16 }, [&](cx::Children &children) {
                for (int position = 0; position < 3; ++position) {
                    const auto id = arrangement.reversed ? 5 - position : 3 + position;
                    if (id != 5 || arrangement.show_last) {
                        const auto group = cx::group(cx::Key { Serial(id) });
                        auto target = cx::node();
                        children.add(Counter(id, target, cx::Modifier {}.size(234, 158)));
                    }
                }
            });
            auto reverse_button = cx::button(
                                      action_label("Reverse"_str, theme::surface),
                                      [order] {
                                          return order.update([](Arrangement next) {
                                              next.reversed = !next.reversed;
                                              return next;
                                          });
                                      },
                                      theme::button_style(true))
                                      .modifier(cx::Modifier {}.size(112, 36));
            auto toggle_button = cx::button(
                                     action_label(arrangement.show_last ? "Hide 05"_str : "Show 05"_str),
                                     [order] {
                                         return order.update([](Arrangement next) {
                                             next.show_last = !next.show_last;
                                             return next;
                                         });
                                     },
                                     theme::button_style())
                                     .modifier(cx::Modifier {}.size(112, 36));
            auto phase_button = cx::button(
                                    theme::button_label("Shift"_str),
                                    [phase] {
                                        return phase.update([](bool current) {
                                            return !current;
                                        });
                                    },
                                    theme::button_style())
                                    .modifier(cx::Modifier {}.size(80, 34));
            auto theme_button = cx::button(
                                    theme::button_label("Accent"_str),
                                    [theme_choice] {
                                        return theme_choice.update([](bool current) {
                                            return !current;
                                        });
                                    },
                                    theme::button_style())
                                    .modifier(cx::Modifier {}.size(80, 34));
            auto appearance = cx::column(
                { .modifier = cx::Modifier {}.size(234, 158).background(theme::surface, 12).padding(18), .gap = 9 },
                {
                    label("Appearance"_str, 12, theme::muted),
                    cx::native(LayoutKind::Leaf).style(examples::block(172, 40, accent, 8)),
                    cx::row({ .gap = 12 }, { rstd::move(phase_button), rstd::move(theme_button) }),
                });
            auto mobile = moving();
            auto destinations = cx::row(
                { .gap = 16 },
                {
                    cx::stack({ .modifier = cx::Modifier {}.size(144, 52).background(theme::canvas, 8).padding(8), .align = { .x = cx::Align::Center } }, [&](cx::Children &children) {
                        if (!is_moved)
                            children.add(mobile);
                    }).key(cx::Key { 1 }),
                    cx::column({ .modifier = cx::Modifier {}.size(144, 52).background(theme::canvas, 8).padding(8), .align = cx::Align::Center }, [&](cx::Children &children) {
                        if (is_moved)
                            children.add(mobile);
                    }).key(cx::Key { 2 }),
                });
            auto move_button = cx::button(
                                   theme::button_label("Move"_str),
                                   [moved] {
                                       return moved.update([](bool current) {
                                           return !current;
                                       });
                                   },
                                   theme::button_style())
                                   .modifier(cx::Modifier {}.size(112, 36));
            auto open = cx::button(
                            theme::button_label("Open dialog"_str),
                            [dialog_shown] {
                                return dialog_shown.set(true);
                            },
                            theme::button_style())
                            .modifier(cx::Modifier {}.size(124, 36));
            Vec<cx::Element> overlays;
            if (is_dialog_shown) {
                auto close = cx::button(
                                 theme::button_label("Close"_str, theme::surface),
                                 [dialog_shown] {
                                     return dialog_shown.set(false);
                                 },
                                 theme::button_style(true))
                                 .modifier(cx::Modifier {}.size(112, 36));
                auto panel = cx::column(
                    { .modifier = cx::Modifier {}.size(320, 152).background(theme::surface, 12).padding(24), .gap = 24 },
                    {
                        theme::label("Dialog"_str, 22, theme::ink, true),
                        rstd::move(close),
                    });
                overlays.push(cx::dialog(rstd::move(panel), [dialog_shown](PopupCloseReason) {
                    return dialog_shown.set(false);
                }));
            }
            auto body = cx::column(
                { .modifier = cx::Modifier {}.size(800, 720).padding(32), .gap = 24 },
                {
                    cx::row({ .gap = 12, .align = cx::Align::Center }, { Title("vui composition"_Str, cx::Modifier {}.width(598)), rstd::move(open) }),
                    cx::row({ .gap = 16 }, { rstd::move(repeated), rstd::move(appearance) }),
                    cx::column(
                        { .gap = 10 },
                        {
                            cx::row(
                                { .gap = 12, .align = cx::Align::Center },
                                {
                                    cx::row_item({ .weight = 1 }, theme::label("Reorder"_str, 18, theme::ink, true)),
                                    rstd::move(reverse_button),
                                    rstd::move(toggle_button),
                                }),
                            rstd::move(keyed),
                        }),
                    cx::column(
                        { .modifier = cx::Modifier {}.size(734, 140).background(theme::surface, 12).padding(20), .gap = 12 },
                        {
                            cx::row(
                                { .gap = 12, .align = cx::Align::Center },
                                {
                                    cx::row_item({ .weight = 1 }, theme::label("Movable content"_str, 18, theme::ink, true).hit_test_visible(false)),
                                    rstd::move(move_button),
                                }),
                            rstd::move(destinations),
                        }),
                });
            return cx::popup_host(rstd::move(body), rstd::move(overlays));
        });
}
} // namespace composition_example
