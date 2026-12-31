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
    auto loose = line_height_sample("32 px"_str, 32);
    auto samples = panel_width(width) >= 410
                       ? cx::row({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = 16 }, { cx::row_item({ .weight = 1 }, rstd::move(compact)), cx::row_item({ .weight = 1 }, rstd::move(loose)) })
                       : cx::column({ .gap = 10 }, { rstd::move(compact), rstd::move(loose) });
    auto line_height = panel_column(cx::elements({ label("Line height"_str, 17, foreground, true), rstd::move(samples) }));
    auto fallback = panel_column(cx::elements({ label("Font fallback"_str, 17, foreground, true),
                                                specimen("Hello   ·   你好   ·   日本語"_str, TextFormatBuilder {}.family("Noto Sans"_str).size(22).wrap(TextWrap::WordOrCharacter).build()),
                                                label("Latin, Chinese and Japanese"_str, 13, muted) }),
                                 16,
                                 panel_width(width) >= 410 ? 167 : paired(width) ? 240
                                                                                 : 0);
    return panel_pair(width, rstd::move(line_height), rstd::move(fallback));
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
                                        label("Emoji · Color fonts"_str, 17, foreground, true),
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
        .modifier(cx::Modifier {}.width(cx::Fill));
}
} // namespace

[[vui::compose]]
auto text_page(PageLayout page) -> cx::Element {
    auto sample = [](cx::Element line, ref<str> value) {
        return cx::row({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = 16, .align = cx::Align::Center },
                       { cx::row_item({ .weight = 1 }, rstd::move(line)), label(value, 12, muted) });
    };
    auto heading = TextFormatBuilder {}.family("Noto Sans"_str).size(28).bold(true).wrap(TextWrap::WordOrCharacter).build();
    auto italic = TextFormatBuilder {}.family("Noto Sans"_str).size(20).italic(true).wrap(TextWrap::WordOrCharacter).build();
    auto ellipsis = TextFormatBuilder {}.family("Noto Sans"_str).size(16).wrap(TextWrap::WordOrCharacter).max_lines(1).overflow(TextOverflow::Ellipsis).build();
    auto typography = panel_column(cx::elements({ split(label("Typography"_str, 17, foreground, true), label("Noto Sans"_str, 12, muted), 26),
                                                  sample(specimen("Good type sets the pace"_str, heading), "28 px"_str),
                                                  sample(specimen("An italic line of text"_str, italic), "20 px"_str),
                                                  divider(),
                                                  sample(specimen("The quick brown fox crosses the field and disappears into the trees on the other side."_str, ellipsis), "Single-line ellipsis"_str) }));
    auto rich_text = rich_text_sample();
    auto examples = cx::column({ .gap = 16 }, {
                                                  rstd::move(typography),
                                                  text_layout_samples(page.width),
                                                  panel_column(cx::elements({ rstd::move(rich_text) })),
                                                  panel_column(cx::elements({ emoji_samples() })),
                                              })
                        .hit_self(false);
    return page.scroll(rstd::move(examples));
}
} // namespace examples::gallery::detail
