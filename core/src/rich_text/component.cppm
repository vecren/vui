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
    bool preserve_generic_families {};
};
struct CssPaintSink {
    using ImageLookup = dyn<rstd::Fn<Option<ImageData>(ref<str>)>>;
    using LocalImageLookup = dyn<rstd::Fn<Option<ImageData>(veccss::NodeHandle)>>;
    using LocalVectorImage = dyn<rstd::Fn<void(Canvas &, veccss::NodeHandle, Rect)>>;
    using VectorImage = dyn<rstd::Fn<void(Canvas &, ref<str>, Rect)>>;
    Canvas &canvas;
    Option<ref<ImageLookup>> lookup;
    Option<ref<LocalImageLookup>> local;
    Option<ref<VectorImage>> vector;
    Option<ref<LocalVectorImage>> local_vector;
    Option<ref<ImageLookup>> mask_lookup;
    Option<ref<VectorImage>> mask_vector;
    Option<Point> pixel_scale;
    LayerColorSpace text_blend_space { LayerColorSpace::LinearRgb };
    void paint(const veccss::Layout &layout, Option<veccss::Rect> viewport = {},
               Option<ref<veccss::Layout::FramePaint>> frames = {},
               Option<ref<veccss::Layout::BorderPaint>> borders = {}) const;
};

enum class RichTextError { InvalidInput,
                           Limit };

class RichTextDocument {
    struct Data;
    rstd::sync::Arc<Data> data_;
    explicit RichTextDocument(rstd::sync::Arc<Data> data);
    friend struct rich_text_detail::View;

  public:
    static auto from_html(ref<str> source) -> Result<RichTextDocument, RichTextError>;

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

namespace rich_text_detail {
struct ReadSelection;
}

// Share a region between nodes whose context menus should keep the same selection.
class SelectionRegion {
    friend struct rich_text_detail::ReadSelection;
    Signal<void()> repaint_;
};

// Share one group between independently selectable regions in a window.
class SelectionGroup {
    rstd::rc::Weak<rich_text_detail::ReadSelection> current_;
    friend struct rich_text_detail::ReadSelection;

  public:
    void clear();
    auto select_paragraph() -> bool;
    auto selected() const -> bool;
    auto retain_for_menu(const SelectionRegion &region) -> Option<String>;
};

struct ReadSelectionOptions {
    rstd::rc::Rc<SelectionGroup> group;
    Color highlight;
    compose::OptionalAction<void(Point, const String &, const String &)> on_context;
    compose::OptionalAction<void(bool)> on_copy;
    // Without a region the pointer must hit selected text.
    rstd::rc::Rc<SelectionRegion> region;
    // The document owns reading order and any blocks outside the mounted viewport.
    compose::OptionalAction<String()> region_text;
    compose::OptionalAction<void(Point, const String &, const String &)> on_formula;
};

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

auto selectable_text(UiTextValue value, const ReadSelectionOptions &options, source_location source = source_location::current()) -> Element;

// The parent or the element's style supplies a finite width for document layout.
auto rich_text(RichTextDocument document, const RichTextOptions &options = {},
               source_location source = source_location::current()) -> Element;

}
