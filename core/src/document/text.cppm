export module vui:document.text;
import :text.types;
import :text.images;
import :text.links;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {
struct DocumentTextContent {
    String value, family { String::make("sans"_str) };
    String language { String::make("und"_str) };
    Scalar size { 16 };
    TextDirection direction { TextDirection::Auto };
    TextWrap wrap { TextWrap::WordOrCharacter };
    TextAlignment alignment { TextAlignment::Natural };
    Scalar line_spacing {};
    Option<Scalar> line_height;
    TextLineAdvance line_advance { TextLineAdvance::LineBox };
    TextLineHeightAlignment line_height_alignment { TextLineHeightAlignment::Center };
    GlyphHinting hinting { GlyphHinting::Default };
    Scalar character_spacing {};
    TextSpacing spacing;
    Index max_lines {};
    TextOverflow overflow { TextOverflow::Clip };
    Option<TextAutoSize> auto_size;
    Option<FontSource> source;
    TextLineBreaks line_breaks;
    TextWhitespace whitespace { TextWhitespace::Preserve };
    Option<Scalar> tab_stop_distance;
    Option<unsigned> weight;
    bool bold {}, italic {}, dirty { true };
    Color color { 0, 0, 0, 1 };
    TextColors colors;
    TextDecorations decorations;
    TextInlineImages inline_images;
    TextFontSpans font_spans;
    TextEffects effects;
    Option<Scalar> width;
    Option<Scalar> height;
    Option<TextLayout> layout;
    Option<TextError> error;
    TextBoundaries boundaries;
    TextLinks links;
    TextLinkProjection link_projection;
    Serial links_revision {};

    auto current_links_revision() const -> Serial { return links.spans().is_empty() ? Serial {} : links_revision; }

    void advance_links_revision() {
        if (links_revision == ~Serial {})
            rstd::panic("vui text links revision exhausted");
        ++links_revision;
        link_projection = {};
    }
};
} // namespace vui
