export module vui.examples.gallery:rich_text;
import :style;
import vui.compose;
import vui.examples;
import vui;
import vui.rich_text;
import rstd;

namespace examples::gallery::detail {
constexpr auto gallery_document = R"html(<!DOCTYPE HTML PUBLIC "-//W3C//DTD HTML 4.01//EN" "http://www.w3.org/TR/html4/strict.dtd">
<html lang="en">
<head>
  <title>Field notes — Document layout</title>
  <style type="text/css">
    body { margin: 0; color: #e6e5de; background-color: #171b1b; font-family: "Noto Sans"; font-size: 15px; line-height: 23px; }
    .paper { padding: 24px; }
    .hero { padding: 20px; background-color: #202a29; border: 1px solid #3c504a; }
    .eyebrow { color: #9ad7be; font-size: 12px; font-weight: bold; margin: 0 0 8px; }
    h1 { color: #f7f2de; font-size: 34px; line-height: 41px; margin: 0 0 10px; }
    h2 { color: #f7f2de; font-size: 21px; line-height: 27px; margin: 24px 0 8px; }
    p { margin: 0 0 12px; }
    .hero p { margin-bottom: 0; }
    .accent { color: #eec58c; }
    a { color: #9ad7be; text-decoration: underline; }
    pre { font-family: monospace; font-size: 13px; line-height: 21px; padding: 12px; margin: 8px 0 16px; background-color: #111715; border: 1px solid #374944; }
    ol { padding-left: 28px; margin: 8px 0 14px; }
    li { margin: 0 0 7px; }
    table { width: 100%; margin-bottom: 16px; }
    th, td { border: 1px solid #374944; padding: 7px; }
    th { color: #a9e1ca; background-color: #202a29; text-align: left; }
    .sample { color: #bdc7bf; }
  </style>
</head>
<body>
  <div class="paper">
    <div class="hero">
      <p class="eyebrow">FIELD NOTES / 01</p>
      <h1>A document in motion</h1>
      <p>Resize the window to watch <strong>paragraphs reflow</strong> while <em class="accent">inline emphasis</em> and images stay attached to the text.</p>
    </div>
    <h2>Inside a paragraph</h2>
    <p>Text can carry a small image <img src="gallery-swatch" alt="Color swatch" width="32" height="16"> or an <a href="#spacing">inline link</a>. Both follow the line when it wraps. 中文与 English 可以在同一段落中自然换行。</p>
    <p>Track the <span data-vui-inline="issue">#128</span> discussion or open <span data-vui-inline="issue">#96</span> to compare the previous layout.</p>
    <p class="sample">This paragraph combines UTF-8 text, <strong>bold</strong>, <em>italic</em>, <span style="color: #eec58c; font-size: 19px;">larger type</span> and the entities &copy; and &amp;.</p>
    <p><a href="#spacing">Read more about spacing and paragraph layout</a>.</p>
    <h2>Block spacing</h2>
    <ol start="3">
      <li>Boxes determine the available line width.</li>
      <li>Glyphs and their link rectangles come from the same paragraph layout.</li>
      <li>The canvas draws the resulting text, fills and inline objects.</li>
    </ol>
    <pre>section {
  line-height: 1.5;
  margin-bottom: 12px;
}</pre>
    <h2>Layout summary</h2>
    <table border="1" cellpadding="7" cellspacing="0">
      <thead><tr><th>Input</th><th>Output</th></tr></thead>
      <tbody>
        <tr><td>HTML 4 document</td><td>Element and text tree</td></tr>
        <tr><td>CSS declarations</td><td>Computed styles and boxes</td></tr>
        <tr><td>A paragraph</td><td>Vectext layout and hit geometry</td></tr>
      </tbody>
    </table>
  </div>
</body>
</html>)html"_str;

struct GalleryDocumentSwatch {
    auto obtain_key(const ImageConfiguration &) const -> Result<ImageKey, ImageReadError> {
        return Ok(ImageKey::make<GalleryDocumentSwatch>("gallery-rich-text-swatch"_Str));
    }

    auto load(const ImageKey &) const -> Result<ImageData, ImageReadError> {
        return Ok(examples::make_sample_image());
    }
};

} // namespace examples::gallery::detail

namespace rstd {
using examples::gallery::detail::GalleryDocumentSwatch;

template <>
struct Impl<vui::ImageProvider, GalleryDocumentSwatch> : ImplBase<GalleryDocumentSwatch> {
    auto obtain_key(const vui::ImageConfiguration &configuration) const -> Result<vui::ImageKey, vui::ImageReadError> {
        return self().obtain_key(configuration);
    }

    auto load(const vui::ImageKey &key) const -> Result<vui::ImageData, vui::ImageReadError> {
        return self().load(key);
    }
};
} // namespace rstd

namespace examples::gallery::detail {
[[vui::compose]]
auto rich_text_sample() -> cx::Element {
    auto document = cx::remember([] {
        return cx::require(RichTextDocument::from_html(gallery_document), [](RichTextError) {
            return cx::ComposeError(cx::ComposeStage::Evaluation, Some(UiError::LayoutFailed));
        });
    });
    auto activated = cx::state(String {});
    auto options = cx::remember_ref<RichTextOptions>([activated] {
        auto swatch = default_image_loader().resolve(GalleryDocumentSwatch {}).unwrap();
        return RichTextOptions {
            .on_link = [activated](const RichTextLink &link) {
                activated.set(String::make(link.label.as_str())).unwrap();
            },
            .image = [swatch = rstd::move(swatch)](ref<str> name) -> Option<ImageData> {
                if (name == "gallery-swatch"_str)
                    return Some(ImageData(swatch));
                return None();
            },
            .inline_content = [activated](ref<str> id) -> Option<InlineTextContent> {
                if (id != "issue"_str)
                    return None();
                return Some(InlineTextContent {
                    .placeholder = { .width = 3.6, .height = 1.4, .baseline = Some(1.05), .unit = TextInlineUnit::Em },
                    .children = [activated](UiTextValue alternate) {
                        auto content = label(alternate.text(), 13, foreground, true);
                        return finished_button(rstd::move(content), [activated, alternate] {
                                   activated.set(String::make(alternate.text())).unwrap();
                               },
                                               button_style(true))
                            .modifier(cx::Modifier {}.width(cx::Fill).height(cx::Fill));
                    },
                });
            },
        };
    });
    const auto selection = cx::snapshot(activated);
    auto status = selection.value().is_empty() ? "HTML 4 · CSS"_Str
                                               : rstd::format("Activated {}", selection.value().as_str());
    auto content = cx::rich_text(rstd::move(document), *cx::require(options.get())).modifier(cx::Modifier {}.width(cx::Fill));
    return cx::column({ .gap = 8 }, { label("Rich Text"_str, 20, foreground, true), label(status.as_str(), 13, muted), rstd::move(content) })
        .hit_self(false)
        .modifier(cx::Modifier {}.width(cx::Fill));
}
} // namespace examples::gallery::detail
