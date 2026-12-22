export module vui.js:typography;
import :engine;
import :events;
import :native;
import vui.compose;
import vecjs;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::js::detail {
namespace {
struct Link {
    Serial id;
    JsString target;
};

struct Paragraph {
    String text;
    Vec<TextFontSpan> fonts;
    Vec<TextColorSpan> colors;
    Vec<TextLinkSpan> links;
    Vec<Link> actions;

    void append(const Props &p, cx::CompositionContext &scope) {
        auto content = p.get("text"_str);
        cx::require(content.is_String(), "expected TextRun.text"_str);
        const auto first = Index(text.len().to_primitive());
        text.push_str(content.as_String().value.to_utf8_lossy().as_str());
        const auto end = Index(text.len().to_primitive());
        if (first == end)
            return;
        TextRange range { first, end };
        NativeProps values(p);
        auto bold = values.optional<bool>("bold"_str);
        auto italic = values.optional<bool>("italic"_str);
        Option<Scalar> size;
        if (!p.get("size"_str).is_Undefined())
            size = Some(p.number("size"_str));
        if (bold || italic || size)
            fonts.push(TextFontSpan { range, bold, italic, size });
        if (!p.get("color"_str).is_Undefined())
            colors.push(TextColorSpan { range, rgb(p.number("color"_str)) });
        auto link = p.get("link"_str);
        if (link.is_Undefined())
            return;
        cx::require(link.is_String(), "expected TextRun.link"_str);
        auto &vm = *p.engine.get();
        auto keys = cx::EffectKeys { cx::StableValue<cx::Key> { vm.key(link) } };
        auto saved = cx::require(scope.remember<Serial>(cx::Key { links.len().to_primitive() }, rstd::move(keys), [&]() -> cx::ComposeResult<Serial> {
            return Ok(Serial(++vm.link_serial));
        }));
        auto id = *cx::require(saved.get());
        links.push(TextLinkSpan { range, id });
        actions.push(Link { id, link.as_String().value });
    }

    auto format(const Props &p) const -> UiTextValue {
        NativeProps values(p);
        auto family = values.optional<String>("family"_str);
        auto alignment = values.optional<String>("textAlign"_str);
        auto overflow = values.optional<String>("overflow"_str);
        auto builder = TextFormatBuilder {}.size(p.number("size"_str, 14)).bold(p.boolean("bold"_str, false)).italic(p.boolean("italic"_str, false));
        if (family)
            builder.family(family->as_str());
        if (auto weight = values.optional<u32>("fontWeight"_str))
            builder.weight(weight->to_primitive());
        if (auto limit = values.optional<u32>("maxLines"_str))
            builder.max_lines(limit->to_primitive());
        if (!p.get("lineHeight"_str).is_Undefined())
            builder.line_height(p.number("lineHeight"_str));
        if (!p.get("wrap"_str).is_Undefined())
            builder.wrap(p.boolean("wrap"_str, true) ? TextWrap::WordOrCharacter : TextWrap::None);
        if (alignment) {
            if (alignment->as_str() == "center"_str)
                builder.alignment(TextAlignment::Center);
            else if (alignment->as_str() == "end"_str)
                builder.alignment(TextAlignment::End);
            else {
                cx::require(alignment->as_str() == "start"_str, "invalid text alignment"_str);
                builder.alignment(TextAlignment::Start);
            }
        }
        if (overflow) {
            cx::require(overflow->as_str() == "ellipsis"_str || overflow->as_str() == "clip"_str,
                        "invalid text overflow"_str);
            builder.overflow(overflow->as_str() == "ellipsis"_str ? TextOverflow::Ellipsis : TextOverflow::Clip);
        }
        UiTextValue value(text.as_str());
        value.color = prop_color(p, "color"_str, value.color);
        value.set_format(builder.build());
        if (!fonts.is_empty() || !colors.is_empty() || !links.is_empty()) {
            auto font = TextFontSpans::create(value.text(), fonts.as_slice());
            auto color = TextColors::create(value.text(), colors.as_slice());
            auto link = TextLinks::create(value.text(), links.as_slice());
            cx::require(font.is_ok() && color.is_ok() && link.is_ok(), "invalid text spans"_str);
            value.set_spans({ .fonts = font.unwrap(), .colors = color.unwrap(), .links = link.unwrap() });
        }
        return value;
    }
};

auto selectable(const UiTextValue &value, cx::CompositionContext &scope) -> cx::Element {
    auto keys = cx::EffectKeys { cx::StableValue<cx::Key> { cx::Key { value.text() } } };
    auto saved = cx::require(scope.remember<TextEdit>(cx::Key { "selection"_str }, rstd::move(keys), [&]() -> cx::ComposeResult<TextEdit> {
        auto edit = TextEdit::create(value.text(), { .single_line = false, .history_limit = 0 });
        cx::require(edit.is_ok(), "invalid selectable text"_str);
        return Ok(edit.unwrap());
    }));
    auto field = cx::basic_text_field(*cx::require(saved.get()), { .appearance = { .format = value.format(), .text = value.color, .caret = { 0, 0, 0, 0 } }, .read_only = true, .max_lines = 0 });
    return cx::with_semantics(rstd::move(field), { .role = SemanticsRole::Text, .label = String::make(value.text()), .merge_descendants = true });
}

auto build(const Props &p, cx::CompositionContext &scope) -> cx::Element {
    auto &vm = *p.engine.get();
    const auto children = p.get("children"_str);
    Paragraph data;
    if (vm.runtime.heap().is_array(children).unwrap_or(false)) {
        const auto count = vm.length(children);
        cx::require(count <= 65536, "too many text runs"_str);
        for (Index i {}; i < count; ++i) {
            auto run = vm.at(children, i);
            if (run.is_Object() && !vm.runtime.heap().is_array(run).unwrap_or(false))
                data.append(Props { p.engine.clone(), vm.pin(run) }, scope);
            else
                data.text.push_str(vm.text(run).as_str());
        }
    } else
        data.text = p.label();
    auto value = data.format(p);
    if (p.boolean("selectable"_str, false)) {
        cx::require(!value.spans(), "selectable text requires plain content"_str);
        return selectable(value, scope);
    }
    if (!data.links.is_empty())
        return cx::linked_text(rstd::move(value), [actions = rstd::rc::make_rc<Vec<Link>>(rstd::move(data.actions)), callback = Callback(p, "onLink"_str, scope)](Serial id) {
            for (const auto &entry : *actions)
                if (id == entry.id) {
                    callback.invoke([&](Engine &vm) {
                        return vm.pin(Value::String(entry.target));
                    });
                    return;
                }
        });
    return cx::with_semantics(cx::text(rstd::move(value)),
                              { .role = SemanticsRole::Text, .label = rstd::move(data.text) });
}

struct TextTag {};
}

export auto styled_text(Props props, cx::CallIdentity identity, cx::CompositionContext &scope) -> cx::Element {
    if (props.boolean("selectable"_str, false) || props.get("children"_str).is_Object())
        return cx::component<TextTag>(rstd::move(identity), [props = rstd::move(props)](cx::CompositionContext &scope) {
            return at_site(props.site, [&] {
                return NativeProps(props).bind_root(build(props, scope), scope);
            });
        });
    return NativeProps(props).bind_root(build(props, scope), scope).identity(rstd::move(identity));
}
}
