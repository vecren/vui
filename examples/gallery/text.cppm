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
    auto rich_text = rich_text_sample(width);
    auto examples = cx::Column {
        rstd::move(typography),
        text_layout_samples(width),
        rstd::move(rich_text),
    }
                        .style(NodeStyleBuilder {}.horizontal(Alignment::Stretch).hit_self(false).build())
                        .gap(16);
    return cx::scroll_view(rstd::move(examples), touch_scroll()).style(fill().build());
}
} // namespace examples::gallery::detail
