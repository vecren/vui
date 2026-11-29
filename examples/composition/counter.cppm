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
auto Title(String value) -> cx::Element {
    return theme::label(value, 28, theme::ink, true);
}

auto MakeMovingBadge() -> cx::MovableContent {
    return cx::MovableContent([] [[vui::compose]] () -> cx::Element {
        auto saved = cx::state(0);
        auto count = saved;
        auto value = cx::read(count.value());
        auto accent = cx::read(theme::local_accent);
        auto title = rstd::format("Count {}", value.value());
        return cx::button(
                   theme::button_label(title.as_str(), theme::surface, 12),
                   [count] { return count.update([](int value) { return value + 1; }); },
                   ButtonStyleBuilder{theme::button_style(true)}.normal(accent.value()).build())
            .style(NodeStyleBuilder{}.width(112).height(36).horizontal(Alignment::Center).build());
    });
}

auto MakeIncrement(cx::State<int> count) -> cx::Action<cx::ComposeResult<empty>()> {
    return cx::Action<cx::ComposeResult<empty>()>{[count] {
        return count.update([](int current) { return current + 1; });
    }};
}

[[vui::compose]]
auto Counter(int id, cx::NodeRef target) -> cx::Element {
    auto accent = cx::read(theme::local_accent);
    auto saved = cx::state(0);
    auto count = saved;
    auto value = cx::read(count.value());
    cx::effect({}, [id, target](cx::CommittedContext &context) -> cx::ComposeResult<cx::EffectLease> {
        auto resolved = context.resolve(target);
        if (resolved.is_err())
            return Err(resolved.unwrap_err());
        auto node = resolved.unwrap();
        auto configured = context.session().document().base_style(node);
        if (configured.is_err())
            return Err(cx::ComposeError(cx::ComposeStage::Effect, Some(configured.unwrap_err())));
        auto style = configured.unwrap();
        rstd::io::eprintln("composition mounted id={} slot={} generation={} padding={} gap={} width={} height={}",
            id, node.slot, node.generation, style.layout.padding, style.layout.gap,
            style.layout.width.unwrap_or(0), style.layout.height.unwrap_or(0));
        return Ok(cx::EffectLease([id, node] {
            rstd::io::eprintln("composition released id={} slot={} generation={}", id, node.slot, node.generation);
        }));
    });
    auto title = rstd::format("Counter {:02}", id);
    auto number = rstd::format("{}", value.value());
    auto minus = cx::button(theme::button_label("-"_str, theme::ink, 20), [count] {
        return count.update([](int current) { return current - 1; });
    }, theme::button_style()).style(NodeStyleBuilder{}.width(80).height(34).build());
    auto plus = cx::button(theme::button_label("+"_str, theme::surface, 20), MakeIncrement(count),
                           ButtonStyleBuilder{theme::button_style(true)}.normal(accent.value()).build())
                    .style(NodeStyleBuilder{}.width(80).height(34).build());
    return cx::column({
        label(title.as_str(), 12, theme::muted),
        theme::label(number.as_str(), 32, theme::ink, true),
        cx::row({rstd::move(minus), rstd::move(plus)}).gap(12),
    });
}
} // namespace composition_example
