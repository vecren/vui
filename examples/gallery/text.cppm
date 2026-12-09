export module vui.examples.gallery:text;
import :style;
import :rich_text;
import vui.compose;
import rstd;

namespace examples::gallery::detail {
namespace {
auto specimen(ref<str> text, TextFormat format) -> cx::Element {
    return cx::with_semantics(
        cx::text(text).format(format).color(foreground).style(label_style().horizontal(Alignment::Stretch).build()),
        { .role = SemanticsRole::Text, .label = String::make(text) });
}

auto line_height_sample(ref<str> title, Scalar height) -> cx::Element {
    return cx::Column {
        label(title, 13, muted),
        specimen("Morning light\nthrough the window."_str,
                 TextFormatBuilder {}.family("Noto Sans"_str).size(15).line_height(height).build()),
    }
        .style(NodeStyleBuilder {}.horizontal(Alignment::Stretch).build())
        .gap(4);
}

auto text_layout_samples(Scalar width) -> cx::Element {
    auto compact = line_height_sample("20 px"_str, 20);
    auto loose = line_height_sample("28 px"_str, 28);
    auto line_heights = width >= 400
                            ? cx::Row { rstd::move(compact).weight(1), rstd::move(loose).weight(1) }.gap(16)
                            : cx::Column { rstd::move(compact), rstd::move(loose) }.gap(10);
    return cx::Column {
        label("Line height"_str, 15, foreground, true),
        rstd::move(line_heights).style(NodeStyleBuilder {}.horizontal(Alignment::Stretch).build()),
        divider(),
        label("Single-line ellipsis"_str, 15, foreground, true),
        specimen("The quick brown fox crosses the field and disappears into the trees on the other side."_str,
                 TextFormatBuilder {}.family("Noto Sans"_str).size(15).wrap(TextWrap::WordOrCharacter).max_lines(1).overflow(TextOverflow::Ellipsis).build()),
    }
        .style(panel().background(panel_surface).build())
        .gap(8);
}

auto emoji_samples() -> cx::Element {
    auto format = [](ref<str> family, Scalar size) {
        return TextFormatBuilder {}.family(family).size(size).wrap(TextWrap::WordOrCharacter).build();
    };
#if defined(__APPLE__)
    auto emoji_family = "Apple Color Emoji"_str;
#elif defined(_WIN32)
    auto emoji_family = "Segoe UI Emoji"_str;
#else
    auto emoji_family = "Noto Color Emoji"_str;
#endif
    return cx::Column {
        label("Emoji · Color fonts"_str, 15, foreground, true),
        label("16 px / 32 px"_str, 13, muted),
        specimen("😀 🎨 🌈 🚀"_str, format(emoji_family, 16)),
        specimen("😀 🎨 🌈 🚀"_str, format(emoji_family, 32)),
        divider(),
        label("Skin tone · ZWJ · Flag · Keycap"_str, 13, muted),
        specimen("👍🏽 👩‍💻 🇨🇳 1️⃣"_str, format(emoji_family, 26)),
        label("Text / emoji presentation (VS15 / VS16)"_str, 13, muted),
        specimen("♥︎ / ♥️    ☀︎ / ☀️"_str, format("Noto Sans"_str, 24)),
        label("Mixed text and emoji"_str, 13, muted),
        specimen("Hello 🌍 · 你好 👋 · 日本語 🌸"_str, format("Noto Sans"_str, 18)),
    }
        .style(panel().background(panel_surface).build())
        .gap(6);
}
} // namespace

[[vui::compose]]
auto text_page(Scalar width) -> cx::Element {
    auto typography = cx::Column {
        label("Typography"_str, 15, foreground, true),
        specimen("Good type sets the pace"_str,
                 TextFormatBuilder {}.family("Noto Sans"_str).size(25).bold(true).build()),
        specimen("An italic line of text"_str,
                 TextFormatBuilder {}.family("Noto Sans"_str).size(15).italic(true).build()),
        specimen("Font fallback · 中文 · 日本語"_str, text_format(15)),
    }
                          .style(panel().background(panel_surface).build())
                          .gap(6);
    auto rich_text = rich_text_sample();
    auto examples = cx::Column {
        rstd::move(typography),
        emoji_samples(),
        text_layout_samples(width),
        rstd::move(rich_text),
    }
                        .style(NodeStyleBuilder {}.horizontal(Alignment::Stretch).hit_self(false).build())
                        .gap(16);
    return cx::scroll_view(rstd::move(examples), touch_scroll()).style(fill().build());
}
} // namespace examples::gallery::detail
