export module vui.examples.composition.counter;
import vui.compose;
import vui.examples;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace composition_example {
using namespace vui;
namespace cx = vui::compose;
namespace theme = examples::theme;

auto label(ref<str> value, Scalar size, Color color = theme::ink) -> cx::Element {
    return theme::label(value, size, color);
}

[[vui::compose]]
auto Title(String value, cx::Modifier modifier) -> cx::Element {
    return theme::label(value, 28, theme::ink, true).modifier(modifier);
}

[[vui::compose]]
auto current_accent() -> Color {
    return cx::read(theme::local_accent);
}

auto MakeMovingBadge() -> cx::MovableContent {
    return cx::MovableContent([] [[vui::compose]] () -> cx::Element {
        auto count = cx::state(0);
        const auto value = count.get();
        auto accent = current_accent();
        auto title = rstd::format("Count {}", value);
        return cx::button(
                   theme::button_label(title.as_str(), theme::surface, 12),
                   [count] {
                       return count.update([](int value) {
                           return value + 1;
                       });
                   },
                   ButtonStyleBuilder { theme::button_style(true) }.normal(accent).build())
            .modifier(cx::Modifier {}.size(112, 36));
    });
}

auto MakeIncrement(cx::State<int> count) -> cx::Action<cx::ComposeResult<empty>()> {
    return [count] {
        return count.update([](int current) {
            return current + 1;
        });
    };
}

[[vui::compose]]
void log_counter_lifetime(int id, cx::NodeRef target) {
    cx::effect({ id, target }, [id, target](cx::CommittedContext &context) -> cx::ComposeResult<cx::EffectLease> {
        auto resolved = context.resolve(target);
        if (resolved.is_err())
            return Err(resolved.unwrap_err());
        auto node = resolved.unwrap();
        rstd::io::eprintln("composition mounted id={} slot={} generation={}", id, node.slot, node.generation);
        return Ok(cx::EffectLease([id, node] {
            rstd::io::eprintln("composition released id={} slot={} generation={}", id, node.slot, node.generation);
        }));
    });
}

[[vui::compose]]
auto Counter(int id, cx::NodeRef target, cx::Modifier modifier) -> cx::Element {
    auto accent = current_accent();
    auto count = cx::state(0);
    const auto value = count.get();
    log_counter_lifetime(id, target);
    auto title = rstd::format("Counter {:02}", id);
    auto number = rstd::format("{}", value);
    auto minus = cx::button(theme::button_label("-"_str, theme::ink, 20), [count] {
                     return count.update([](int current) {
                         return current - 1;
                     });
                 },
                            theme::button_style())
                     .modifier(cx::Modifier {}.size(80, 34));
    auto plus_label = cx::with_semantics(theme::button_label("+"_str, theme::surface, 20),
                                         { .role = SemanticsRole::Text, .label = rstd::format("Increase counter {:02}", id) });
    auto plus = cx::button(rstd::move(plus_label), MakeIncrement(count), ButtonStyleBuilder { theme::button_style(true) }.normal(accent).build())
                    .modifier(cx::Modifier {}.size(80, 34));
    auto panel = cx::column(
        { .modifier = modifier.background(theme::surface, 12).padding(18), .gap = 9, .reference = Some(cx::NodeRef(target)) },
        {
            label(title.as_str(), 12, theme::muted),
            theme::label(number.as_str(), 32, theme::ink, true),
            cx::row({ .gap = 12 }, { rstd::move(minus), rstd::move(plus) }),
        });
    return cx::with_semantics(rstd::move(panel), { .label = rstd::move(title), .value = rstd::move(number) });
}
} // namespace composition_example
