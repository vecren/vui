export module vui.rich_text:component;
export import vui.compose;

using namespace rstd::prelude;

namespace vui::rich_text_detail {
struct View;
}

export namespace vui {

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

struct RichTextOptions {
    compose::OptionalAction<RichTextLinkAction::Signature> on_link;
    // Called during composition. Missing images retain their document layout size.
    compose::OptionalAction<RichTextImageResolver::Signature> image;
};

}

export namespace vui::compose {

// The parent or the element's style supplies a finite width for document layout.
auto rich_text(RichTextDocument document, const RichTextOptions &options = {},
               source_location source = source_location::current()) -> Element;

}
