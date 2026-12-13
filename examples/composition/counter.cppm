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
            .width(112)
            .height(36)
            .align_x(Alignment::Center);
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
        auto configured = context.session().document().base_style(node);
        if (configured.is_err())
            return Err(cx::ComposeError(cx::ComposeStage::Effect, Some(configured.unwrap_err())));
        auto style = configured.unwrap();
        rstd::io::eprintln("composition mounted id={} slot={} generation={} padding={} gap={} width={} height={}",
                           id,
                           node.slot,
                           node.generation,
                           style.layout.padding,
                           style.layout.gap,
                           style.layout.width.unwrap_or(0),
                           style.layout.height.unwrap_or(0));
        return Ok(cx::EffectLease([id, node] {
            rstd::io::eprintln("composition released id={} slot={} generation={}", id, node.slot, node.generation);
        }));
    });
}

[[vui::compose]]
auto Counter(int id, cx::NodeRef target) -> cx::Element {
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
                     .style(NodeStyleBuilder {}.width(80).height(34).build());
    auto plus_label = cx::with_semantics(theme::button_label("+"_str, theme::surface, 20),
                                         { .role = SemanticsRole::Text, .label = rstd::format("Increase counter {:02}", id) });
    auto plus = cx::button(rstd::move(plus_label), MakeIncrement(count), ButtonStyleBuilder { theme::button_style(true) }.normal(accent).build())
                    .width(80)
                    .height(34);
    auto panel = cx::Column {
        label(title.as_str(), 12, theme::muted),
        theme::label(number.as_str(), 32, theme::ink, true),
        cx::Row { rstd::move(minus), rstd::move(plus) }.gap(12),
    }
                     .style(NodeStyleBuilder {}.radius(12).build())
                     .background(theme::surface)
                     .gap(9)
                     .padding(18);
    return cx::with_semantics(rstd::move(panel), { .label = rstd::move(title), .value = rstd::move(number) });
}
} // namespace composition_example
