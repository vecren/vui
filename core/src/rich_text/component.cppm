export module vui.rich_text:component;
export import vui.compose;
export import veccss;
import rstd;

using namespace rstd::prelude;

namespace vui::rich_text_detail {
struct View;
}

export namespace vui {

// Keep the shaped paragraph in veccss::Layout so measuring and painting use the same glyphs.
struct CssTextBackend {
    UiDocument &document;
};
struct CssTextSelection {
    veccss::TextBoundary anchor, cursor;
    Color highlight;
};
struct CssPaintSink {
    using ImageLookup = dyn<rstd::Fn<Option<ImageData>(ref<str>)>>;
    using RasterLookup = dyn<rstd::Fn<Option<ImageData>(ref<str>, veccss::StyleImageUse, ImageRasterTarget)>>;
    using LocalImageLookup = dyn<rstd::Fn<Option<ImageData>(veccss::NodeHandle)>>;
    using LocalVectorImage = dyn<rstd::Fn<void(Canvas &, veccss::NodeHandle, Rect)>>;
    using MaskReference = dyn<rstd::Fn<bool(Canvas &, ref<str>, Rect, veccss::MaskMode)>>;
    using VectorImage = dyn<rstd::Fn<void(Canvas &, ref<str>, Rect)>>;
    Canvas &canvas;
    Option<ref<ImageLookup>> lookup;
    Option<ref<LocalImageLookup>> local;
    Option<ref<VectorImage>> vector;
    Option<ref<LocalVectorImage>> local_vector;
    Option<ref<ImageLookup>> mask_lookup;
    Option<ref<VectorImage>> mask_vector;
    Option<ref<MaskReference>> mask_reference;
    Option<Point> pixel_scale;
    LayerColorSpace text_blend_space { LayerColorSpace::LinearRgb };
    Option<ref<RasterLookup>> raster_lookup;
    LayerColorSpace image_blend_space { LayerColorSpace::LinearRgb };
    void paint(const veccss::Layout &layout, Option<veccss::Rect> viewport = {},
               Option<ref<veccss::Layout::FramePaint>> frames = {},
               Option<ref<veccss::Layout::BorderPaint>> borders = {}, Option<CssTextSelection> selection = {}) const;
};

enum class RichTextError { InvalidInput,
                           Limit };

class RichTextDocument {
    struct Data;
    rstd::sync::Arc<Data> data_;
    explicit RichTextDocument(rstd::sync::Arc<Data> data);
    friend struct rich_text_detail::View;

  public:
    static auto from_html(ref<str> source, const veccss::CssPolicy &policy = {}) -> Result<RichTextDocument, RichTextError>;

    // Unique nonempty image sources in document order, borrowed from this document.
    auto image_sources() const [[clang::lifetimebound]] -> slice<ref<str>>;

    RichTextDocument(const RichTextDocument &other);
    RichTextDocument(RichTextDocument &&) noexcept;
    auto operator=(RichTextDocument other) noexcept -> RichTextDocument &;
    ~RichTextDocument();
};

struct RichTextLink {
    // Identifies one occurrence within the source document.
    Serial id;
    String target;
    String label;
};

using RichTextLinkAction = compose::Action<void(const RichTextLink &)>;
using RichTextImageResolver = compose::Action<Option<ImageData>(ref<str>)>;

struct InlineTextPlaceholder {
    Scalar width, height;
    // Distance from the top to the text baseline, in the same unit as height.
    Option<Scalar> baseline;
    TextInlineUnit unit { TextInlineUnit::Logical };
};

struct InlineTextContent {
    InlineTextPlaceholder placeholder;
    compose::ContentFor<UiTextValue> children;
};

struct RichTextOptions {
    compose::OptionalAction<RichTextLinkAction::Signature> on_link;
    // Called during composition. Missing images retain their document layout size.
    compose::OptionalAction<RichTextImageResolver::Signature> image;
    Option<ReadSelectionOptions> selection;
    // Resolve <span data-vui-inline="id">alternate text</span> during composition.
    // A missing ID keeps the original span. Each match gets its own content scope.
    compose::OptionalAction<Option<InlineTextContent>(ref<str>)> inline_content;
    compose::OptionalAction<void(Point, const String &, const String &)> on_formula;
};

}

export namespace rstd {
template <>
struct Impl<veccss::TextBackend, vui::CssTextBackend> : ImplBase<vui::CssTextBackend> {
    auto layout(const veccss::TextRequest &request) const -> Result<veccss::ParagraphLayout, veccss::Error>;
};
template <>
struct Impl<veccss::PaintSink, vui::CssPaintSink> : ImplBase<vui::CssPaintSink> {
    void fill(veccss::Rect rect, veccss::Color color, veccss::Scalar radius) const;
    void text(const veccss::ParagraphLayout &paragraph, veccss::Point point) const;
    void image(ref<str> source, veccss::Rect rect, veccss::ImagePaint paint) const;
};
}

export namespace vui::compose {

// The parent or the element's style supplies a finite width for document layout.
auto rich_text(RichTextDocument document, const RichTextOptions &options = {},
               source_location source = source_location::current()) -> Element;

}
