export module vui.examples.gallery:text;
import :style;
import :rich_text;
import vui.compose;
import rstd;

namespace examples::gallery::detail {
namespace {
auto specimen(ref<str> text, TextFormat format) -> cx::Element {
    return cx::with_semantics(
        cx::text(text).format(format).color(foreground).style(label_style().build()).modifier(cx::Modifier {}.width(cx::Fill)),
        { .role = SemanticsRole::Text, .label = String::make(text) });
}

auto line_height_sample(ref<str> title, Scalar height) -> cx::Element {
    return cx::column({ .gap = 4 }, {
                                        label(title, 13, muted),
                                        specimen("Morning light\nthrough the window."_str, TextFormatBuilder {}.family("Noto Sans"_str).size(15).line_height(height).build()),
                                    })
        .modifier(cx::Modifier {}.width(cx::Fill));
}

auto text_layout_samples(Scalar width) -> cx::Element {
    auto compact = line_height_sample("20 px"_str, 20);
    auto loose = line_height_sample("28 px"_str, 28);
    auto line_heights = width >= 400
                            ? cx::row({ .gap = 16 }, { cx::row_item({ .weight = 1 }, rstd::move(compact)), cx::row_item({ .weight = 1 }, rstd::move(loose)) })
                            : cx::column({ .gap = 10 }, { rstd::move(compact), rstd::move(loose) });
    return cx::column({ .gap = 8 }, {
                                        label("Line height"_str, 15, foreground, true),
                                        rstd::move(line_heights).modifier(cx::Modifier {}.width(cx::Fill)),
                                        divider(),
                                        label("Single-line ellipsis"_str, 15, foreground, true),
                                        specimen("The quick brown fox crosses the field and disappears into the trees on the other side."_str, TextFormatBuilder {}.family("Noto Sans"_str).size(15).wrap(TextWrap::WordOrCharacter).max_lines(1).overflow(TextOverflow::Ellipsis).build()),
                                    })
        .modifier(cx::Modifier {}.width(cx::Fill).background(panel_surface, panel_radius).padding(panel_padding));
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
    return cx::column({ .gap = 6 }, {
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
                                    })
        .modifier(cx::Modifier {}.width(cx::Fill).background(panel_surface, panel_radius).padding(panel_padding));
}
} // namespace

[[vui::compose]]
auto text_page(Scalar width) -> cx::Element {
    auto typography = cx::column({ .gap = 6 }, {
                                                   label("Typography"_str, 15, foreground, true),
                                                   specimen("Good type sets the pace"_str, TextFormatBuilder {}.family("Noto Sans"_str).size(25).bold(true).build()),
                                                   specimen("An italic line of text"_str, TextFormatBuilder {}.family("Noto Sans"_str).size(15).italic(true).build()),
                                                   specimen("Font fallback · 中文 · 日本語"_str, text_format(15)),
                                               })
                          .modifier(cx::Modifier {}.width(cx::Fill).background(panel_surface, panel_radius).padding(panel_padding));
    auto rich_text = rich_text_sample();
    auto examples = cx::column({ .gap = 16 }, {
                                                  rstd::move(typography),
                                                  emoji_samples(),
                                                  text_layout_samples(width),
                                                  rstd::move(rich_text),
                                              })
                        .hit_self(false)
                        .modifier(cx::Modifier {}.width(cx::Fill));
    return cx::scroll_view(rstd::move(examples), touch_scroll()).modifier(fill_size());
}
} // namespace examples::gallery::detail
