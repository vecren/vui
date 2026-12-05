export module vui.examples.gallery:rich_text;
import :style;
import vui.compose;
import vui.examples;
import vui.image;
import veccss.html;
import rstd;

namespace examples::gallery::detail {
using rstd::rc::Rc;
using rstd::sync::Arc;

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
    <p class="sample">This paragraph combines UTF-8 text, <strong>bold</strong>, <em>italic</em>, <span style="color: #eec58c; font-size: 19px;">larger type</span> and the entities &copy; and &amp;.</p>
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
        <tr><td>HTML 4.01 document</td><td>Element and text tree</td></tr>
        <tr><td>CSS declarations</td><td>Computed styles and boxes</td></tr>
        <tr><td>A paragraph</td><td>Vectext layout and hit geometry</td></tr>
      </tbody>
    </table>
  </div>
</body>
</html>)html"_str;

auto canvas_color(veccss::Color color) -> Color {
    return Color::from_srgba8(color.red, color.green, color.blue, color.alpha).unwrap();
}

auto css_rect(vectext::Rect rect) -> veccss::Rect { return { rect.x, rect.y, rect.width, rect.height }; }
auto canvas_rect(veccss::Rect rect) -> Rect { return { rect.x, rect.y, rect.width, rect.height }; }

auto text_alignment(veccss::TextAlign value) -> TextAlignment {
    switch (value) {
    case veccss::TextAlign::Center:
        return TextAlignment::Center;
    case veccss::TextAlign::End:
        return TextAlignment::End;
    case veccss::TextAlign::Left:
        return TextAlignment::Left;
    case veccss::TextAlign::Right:
        return TextAlignment::Right;
    case veccss::TextAlign::Justify:
    case veccss::TextAlign::Start:
        return TextAlignment::Start;
    }
    return TextAlignment::Start;
}

auto text_direction(veccss::Direction value) -> TextDirection {
    switch (value) {
    case veccss::Direction::Ltr:
        return TextDirection::LeftToRight;
    case veccss::Direction::Rtl:
        return TextDirection::RightToLeft;
    case veccss::Direction::Auto:
        return TextDirection::Auto;
    }
    return TextDirection::Auto;
}

struct GalleryParagraph {
    TextLayout layout;
    Color base;
    TextColors colors;
    TextDecorations decorations;
    TextInlineImages inline_images;
};

struct GalleryDocumentText {
    vectext::SystemTextService &service;

    auto layout(const veccss::TextRequest &request) const -> Result<veccss::ParagraphLayout, veccss::Error> {
        Vec<vectext::TextFontSpan> fonts;
        Vec<TextColorSpan> colors;
        Vec<TextDecorationSpan> decorations;
        for (const auto &span : request.spans) {
            const TextRange range { span.range.begin, span.range.end };
            const auto &style = span.style;
            const auto color = canvas_color(style.color);
            const auto bold = style.font_weight >= 600;
            if (bold != (request.style.font_weight >= 600) || style.italic != request.style.italic ||
                style.font_size != request.style.font_size) {
                fonts.push({ range, Some(bool(bold)), Some(bool(style.italic)), Some(Scalar(style.font_size)) });
            }
            if (style.color != request.style.color)
                colors.push({ range, color });
            if (style.underline || style.strike)
                decorations.push({ .range = range, .underline = style.underline ? color : white(0), .strikethrough = style.strike ? color : white(0) });
        }
        Vec<vectext::TextInlineObject> objects;
        for (const auto &image : request.images) {
            const auto descent = image.vertical_align == veccss::VerticalAlign::Middle ? image.size.height * .4 : 0;
            const auto ascent = image.size.height - descent;
            objects.push({ { image.range.begin, image.range.end }, image.size.width, ascent, descent, { 0, -ascent, image.size.width, image.size.height } });
        }
        auto font_spans = vectext::TextFontSpans::create(request.text, fonts.as_slice());
        auto text_colors = TextColors::create(request.text, colors.as_slice());
        auto text_decorations = TextDecorations::create(request.text, decorations.as_slice());
        auto inline_objects = vectext::TextInlineObjects::create(request.text, objects.as_slice());
        if (!font_spans || !text_colors || !text_decorations || !inline_objects)
            return Err(veccss::Error::Backend);
        const auto unwrapped = request.white_space == veccss::WhiteSpace::Pre ||
                               request.white_space == veccss::WhiteSpace::NoWrap;
        auto laid_out = service.layout({
            .text = request.text,
            .family = request.style.font_family->is_empty() ? "Noto Sans"_str : request.style.font_family,
            .size = request.style.font_size,
            .width = Some(Scalar(request.width)),
            .direction = text_direction(request.direction),
            .wrap = unwrapped ? TextWrap::None : TextWrap::WordOrCharacter,
            .bold = request.style.font_weight >= 600,
            .italic = request.style.italic,
            .alignment = text_alignment(request.alignment),
            .inline_objects = inline_objects.unwrap(),
            .font_spans = font_spans.unwrap(),
            .line_height = request.line_height > 0 ? Some(Scalar(request.line_height)) : None<Scalar>(),
        });
        if (!laid_out)
            return Err(veccss::Error::Backend);
        auto layout = laid_out.unwrap();
        auto layout_objects = layout.inline_objects();
        Vec<Option<TextInlineImage>> image_frames;
        for (usize i {}; i < layout_objects.objects().len(); ++i)
            image_frames.push(Option<TextInlineImage> {});
        auto pending_images = TextInlineImages::create_pending(rstd::move(layout_objects), image_frames.as_slice());
        if (!pending_images)
            return Err(veccss::Error::Backend);
        const auto bounds = layout.logical_bounds();
        veccss::ParagraphLayout result { .size = { bounds.width, bounds.height } };
        for (const auto &placed : layout.inline_boxes())
            result.images.push({ placed.object, css_rect(placed.ink) });
        for (veccss::Index i = 0; usize(i) < request.links.len(); ++i) {
            const auto range = request.links[usize(i)].range;
            auto boxes = layout.range_boxes({ range.begin, range.end });
            if (!boxes)
                return Err(veccss::Error::Backend);
            for (const auto &box : *boxes)
                result.links.push({ i, css_rect(box.bounds) });
        }
        result.data = Some(Arc<dyn<rstd::any::Any>>::make(GalleryParagraph {
            rstd::move(layout),
            canvas_color(request.style.color),
            text_colors.unwrap(),
            text_decorations.unwrap(),
            pending_images.unwrap() }));
        return Ok(rstd::move(result));
    }
};

struct GalleryDocumentPaint {
    Canvas &canvas;
    const ImageData &swatch;

    void fill(veccss::Rect rect, veccss::Color color) const {
        canvas.fill(Shape::rectangle(canvas_rect(rect)), canvas_color(color));
    }
    void text(const veccss::ParagraphLayout &paragraph, veccss::Point point) const {
        if (!paragraph.data)
            return;
        auto data = rstd::any::downcast_ref<GalleryParagraph>(paragraph.data->deref());
        if (data)
            canvas.text(TextLayout((*data)->layout), { point.x, point.y }, (*data)->base, {}, TextColors((*data)->colors), TextDecorations((*data)->decorations), TextInlineImages((*data)->inline_images));
    }
    void image(ref<str> source, veccss::Rect rect) const {
        if (source == "gallery-swatch"_str)
            canvas.image(ImageData(swatch), canvas_rect(rect), { 0, 0, Scalar(swatch.width()), Scalar(swatch.height()) });
    }
};

struct GalleryDocumentSwatch {
    auto obtain_key(const ImageConfiguration &) const -> Result<ImageKey, ImageReadError> {
        return Ok(ImageKey::make<GalleryDocumentSwatch>("gallery-rich-text-swatch"_Str));
    }
    auto load(const ImageKey &) const -> Result<ImageData, ImageReadError> { return Ok(examples::make_sample_image()); }
};
} // namespace examples::gallery::detail

namespace rstd {
using examples::gallery::detail::GalleryDocumentPaint;
using examples::gallery::detail::GalleryDocumentSwatch;
using examples::gallery::detail::GalleryDocumentText;

template <>
struct Impl<veccss::TextBackend, GalleryDocumentText> : ImplBase<GalleryDocumentText> {
    auto layout(const veccss::TextRequest &request) const -> Result<veccss::ParagraphLayout, veccss::Error> {
        return self().layout(request);
    }
};
template <>
struct Impl<veccss::PaintSink, GalleryDocumentPaint> : ImplBase<GalleryDocumentPaint> {
    void fill(veccss::Rect rect, veccss::Color color) const { self().fill(rect, color); }
    void text(const veccss::ParagraphLayout &paragraph, veccss::Point point) const { self().text(paragraph, point); }
    void image(ref<str> source, veccss::Rect rect) const { self().image(source, rect); }
};
template <>
struct Impl<vui::ImageProvider, GalleryDocumentSwatch> : ImplBase<GalleryDocumentSwatch> {
    auto obtain_key(const vui::ImageConfiguration &configuration) const -> Result<vui::ImageKey, vui::ImageReadError> {
        return self().obtain_key(configuration);
    }
    auto load(const vui::ImageKey &key) const -> Result<vui::ImageData, vui::ImageReadError> { return self().load(key); }
};
} // namespace rstd

namespace examples::gallery::detail {
auto document_error(veccss::Error) -> cx::ComposeError {
    return cx::ComposeError(cx::ComposeStage::Evaluation, Some(UiError::LayoutFailed));
}

struct GalleryDocument {
    veccss::html::HtmlDocument html;
    Vec<veccss::ComputedStyle> styles;
    mutable vectext::SystemTextService fonts;
    ImageData swatch;

    GalleryDocument()
        : html(cx::require(veccss::html::parse(gallery_document), document_error)),
          styles(cx::require(veccss::compute_styles(html.tree, html.sheets.as_slice()), document_error)),
          swatch(default_image_loader().resolve(GalleryDocumentSwatch {}).unwrap()) {}

    auto layout(Scalar width) const -> veccss::Layout {
        const GalleryDocumentText text { fonts };
        return cx::require(veccss::layout(html.tree, styles.as_slice(), width, dyn<veccss::TextBackend>::from_ref(text).as_ref()),
                           document_error);
    }
};

struct RichTextPaint {
    Rc<veccss::Layout> layout;
    ImageData image;
    using Node = RichTextPaint;

    auto eq(const RichTextPaint &other) const noexcept -> bool { return Rc<veccss::Layout>::ptr_eq(layout, other.layout); }
    auto ne(const RichTextPaint &other) const noexcept -> bool { return !eq(other); }
    auto create() const -> cx::ComposeResult<Node> { return Ok(Node(*this)); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node = *this;
        return Ok(empty {});
    }
    auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
        auto &paint = context.paint();
        const GalleryDocumentPaint sink { paint.canvas(), image };
        layout->paint(dyn<veccss::PaintSink>::from_ref(sink).as_ref());
        return context.draw_content();
    }
};

[[vui::compose]]
auto rich_text_sample(Scalar width) -> cx::Element {
    if (width <= 0)
        return cx::Stack {};
    auto source = cx::require(cx::remember<Rc<GalleryDocument>>([] {
                                  return rstd::rc::make_rc<GalleryDocument>();
                              }).get());
    auto document = cx::require(cx::remember<Rc<veccss::Layout>>(
                                    cx::EffectKeys { cx::Key { __builtin_bit_cast(Serial, width) } },
                                    [source = source->clone(), width] {
                                        return rstd::rc::make_rc<veccss::Layout>(source.get()->layout(width));
                                    })
                                    .get());
    auto selected = cx::state(false);
    auto active = cx::read(selected).value();
    const auto size = (*document)->size();
    Vec<cx::Element> children;
    children.push(cx::native(LayoutKind::Leaf)
                      .style(NodeStyleBuilder {}.width(size.width).height(size.height).hit_test_visible(false).build())
                      .behavior(RichTextPaint { document->clone(), ImageData((*source)->swatch) }));
    const auto highlight = Color::from_srgba8(155, 217, 192, 44).unwrap();
    auto appearance = ButtonStyleBuilder {}.normal(white(0)).pressed(highlight).focused(highlight).radius(3).build();
    for (const auto &link : (*document)->links()) {
        if (link.target.as_str() != "#spacing"_str)
            continue;
        const auto bounds = link.bounds;
        auto button = cx::button(cx::native(LayoutKind::Leaf).style(NodeStyleBuilder {}.hit_test_visible(false).build()), [selected] {
                          selected.set(true).unwrap();
                      },
                                 appearance)
                          .style(NodeStyleBuilder {}.width(bounds.width).height(bounds.height).horizontal(Alignment::Start).vertical(Alignment::Start).transform({ 1, 0, 0, 1, bounds.x, bounds.y }).build());
        children.push(cx::with_semantics(rstd::move(button),
                                         { .role = SemanticsRole::Link, .label = String::make("Open spacing notes"_str), .actions = semantics_action_mask(SemanticsAction::Activate) }));
    }
    auto document_view = cx::Stack { rstd::move(children) }
                    .style(NodeStyleBuilder {}.width(size.width).height(size.height).hit_self(false).clip({ true, { 0, 0, size.width, size.height }, 10 }).build());
    auto status = label(active ? "Spacing link activated"_str : "HTML 4.01 · CSS"_str, 13, muted);
    return cx::Column { label("Rich Text"_str, 20, foreground, true), rstd::move(status), rstd::move(document_view) }
        .style(NodeStyleBuilder {}.horizontal(Alignment::Stretch).hit_self(false).build()).gap(8);
}
} // namespace examples::gallery::detail
