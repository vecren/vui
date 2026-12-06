export module vui:document.edit;
import :document.memory;
import :document.text;
import :document.content;
import :node.types;
import :node.ownership;
import :node.state;
import :node.style_patch;
import :text.types;
import :text.images;
import :text.links;
import :image.types;
import :layout.protocol;
import :layout.parent_data;
import :modifier.protocol;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui {
struct UiNodeRef {
    Serial batch {};
    usize index {};
    friend auto operator==(UiNodeRef, UiNodeRef) -> bool = default;
};
struct UiLayoutModifier {
    NodeStateKey role;
    mutable Box<rstd::dyn<rstd::FnMut<Result<Size, UiError>(ModifierMeasureContext &, LayoutConstraints)>>> measure;
};
enum class UiEditOperation { Handle,
                             Style,
                             Text,
                             Image,
                             State,
                             Children,
                             Relation,
                             Capacity };
struct UiEditError {
    UiError code;
    Option<UiNodeRef> node;
    UiEditOperation operation;
};
inline auto ui_edit_operation_name(UiEditOperation operation) -> ref<str> {
    switch (operation) {
    case UiEditOperation::Handle:
        return "handle"_str;
    case UiEditOperation::Style:
        return "style"_str;
    case UiEditOperation::Text:
        return "text"_str;
    case UiEditOperation::Image:
        return "image"_str;
    case UiEditOperation::State:
        return "state"_str;
    case UiEditOperation::Children:
        return "children"_str;
    case UiEditOperation::Relation:
        return "relation"_str;
    case UiEditOperation::Capacity:
        return "capacity"_str;
    }
    return "edit"_str;
}
struct UiTextSpans {
    TextFontSpans fonts;
    TextColors colors;
    TextDecorations decorations;
    TextInlineImages inline_images;
    TextLinks links;

    auto matches(ref<str> text) const -> bool {
        return fonts.matches(text) && colors.matches(text) && decorations.matches(text) && inline_images.matches(text) &&
               links.matches(text);
    }
};
class UiTextValue {
    String text_;
    TextFormatValue format_;
    Option<rstd::sync::Arc<UiTextSpans>> spans_;

  public:
    Color color { 0, 0, 0, 1 };
    explicit UiTextValue(ref<str> text = ""_str) : text_(String::make(text)) {}
    UiTextValue(const UiTextValue &other)
        : text_(other.text_.clone()), format_(other.format_), spans_(other.spans_.clone()), color(other.color) {}
    UiTextValue(UiTextValue &&) = default;
    auto operator=(UiTextValue other) -> UiTextValue & {
        text_ = rstd::move(other.text_);
        format_ = rstd::move(other.format_);
        spans_ = rstd::move(other.spans_);
        color = other.color;
        return *this;
    }
    auto text() const -> ref<str> { return text_.as_str(); }
    void set_format(TextFormat value) { format_ = TextFormatValue(value); }
    auto format() const [[clang::lifetimebound]] -> TextFormat { return format_.view(); }
    // An explicit empty value clears authored spans; plain text leaves unrelated spans on unchanged text alone.
    void set_spans(UiTextSpans value) { spans_ = Some(rstd::sync::Arc<UiTextSpans>::make(rstd::move(value))); }
    auto spans() const [[clang::lifetimebound]] -> const UiTextSpans * { return spans_ ? &**spans_ : nullptr; }
};
struct UiImageValue {
    Option<ImageData> data;
    ImageFit fit { ImageFit::Contain };
    ImageSampling sampling { ImageSampling::Linear };
    Color tint { 1, 1, 1, 1 };
    ImageRadialFill radial;
    Option<ImageResidentRequest> resident;
};
struct UiNodeState {
    virtual ~UiNodeState() = default;
    virtual auto type() const -> rstd::any::TypeId = 0;
};
template <class T>
struct UiStoredState final : UiNodeState {
    T value;
    explicit UiStoredState(T source) : value(rstd::move(source)) {}
    auto type() const -> rstd::any::TypeId override { return rstd::any::TypeId::of<T>(); }
};
struct UiStatePatch {
    virtual ~UiStatePatch() = default;
    virtual auto type() const -> rstd::any::TypeId = 0;
    virtual void publish(UiNodeState &) = 0;
};
struct UiNodeStateSlot {
    NodeStateKey key;
    Box<UiNodeState> value;
};
struct UiNodeStateUpdate {
    NodeStateKey key;
    Box<UiStatePatch> value;
};
inline auto node_state(detail::DocumentVector<UiNodeStateSlot> &slots, NodeStateKey key) -> UiNodeState * {
    for (auto &slot : slots)
        if (slot.key == key)
            return &*slot.value;
    return nullptr;
}
class UiDocument;
// Rebuild the order from old child ranges and inserted transaction references.
class UiChildListPatch {
    struct Part {
        usize first {}, count {};
        Option<UiNodeRef> inserted;
    };
    detail::DocumentVector<Part> parts_ { detail::document_allocator() };
    friend class UiDocument;

  public:
    void retain(usize first, usize count) {
        if (count != usize())
            parts_.push({ first, count });
    }
    void insert(UiNodeRef child) { parts_.push({ {}, {}, Some(child) }); }
};
class UiEditBatch {
    struct ChildPatch {
        UiChildListPatch request;
        detail::DocumentVector<UiId> detached { detail::document_allocator() };
        usize size {};
    };
    struct Entry {
        Option<UiId> existing;
        LayoutKind kind { LayoutKind::Item };
        Option<NodeStylePatch> style;
        Option<UiTextValue> text;
        Option<UiImageValue> image;
        Option<Vec<UiNodeRef>> children;
        Option<detail::DocumentBox<ChildPatch>> child_patch;
        Option<ParentData> parent_data;
        detail::DocumentVector<UiNodeStateSlot> states { detail::document_allocator() };
        detail::DocumentVector<UiNodeStateUpdate> patches { detail::document_allocator() };
        Option<UiTreePermit> children_owner;
        Option<UiTextValue> before_text;
        Option<UiImageValue> before_image;
        Option<detail::DocumentBox<rstd::dyn<Layout>>> layout;
        Option<Vec<UiLayoutModifier>> layout_modifiers;
        bool preserve_mount {};
    };
    class EntryIndex {
        struct Key {
            UiId id;
            friend auto operator<(const Key &a, const Key &b) -> bool {
                if (a.id.slot != b.id.slot)
                    return a.id.slot < b.id.slot;
                if (a.id.generation != b.id.generation)
                    return a.id.generation < b.id.generation;
                return a.id.session < b.id.session;
            }
        };
        rstd::collections::BTreeMap<Key, usize> entries_;

      public:
        auto get(UiId id) const -> Option<usize> {
            auto index = entries_.get(Key { id });
            return index ? Some(usize(**index)) : None<usize>();
        }
        void insert(UiId id, usize index) { entries_.insert({ id }, index); }
    };
    detail::DocumentVector<Entry> entries_ { detail::document_allocator() };
    EntryIndex indices_;
    detail::DocumentVector<UiId> removed_ { detail::document_allocator() };
    struct Recycle {
        UiId root;
        bool reuse_storage;
    };
    detail::DocumentVector<Recycle> recycled_ { detail::document_allocator() };
    UiTreeAccess access_;
    struct FreshContent {
        Option<detail::DocumentBox<DocumentTextContent>> text;
        Option<detail::DocumentBox<DocumentImageContent>> image;
    };
    using FreshContentMap = detail::DocumentMap<usize, FreshContent>;
    mutable Option<detail::DocumentBox<FreshContentMap>> measured_content_;
    Serial owner_ { new_session() };
    Option<UiError> error_;
    auto entry(UiNodeRef ref) -> Entry * {
        if (ref.batch != owner_ || ref.index >= entries_.len()) {
            error_ = Some(UiError::InvalidId);
            return nullptr;
        }
        return &entries_[ref.index];
    }
    friend class UiDocument;

  public:
    explicit UiEditBatch(UiTreeAccess access = {}) : access_(rstd::move(access)) {}
    auto existing_id(UiNodeRef ref) const -> Option<UiId> {
        return ref.batch == owner_ && ref.index < entries_.len() ? entries_[ref.index].existing : None<UiId>();
    }
    auto existing(UiId id) -> UiNodeRef {
        if (auto index = indices_.get(id))
            return { owner_, *index };
        UiNodeRef result { owner_, entries_.len() };
        entries_.push({ Some(id) });
        indices_.insert(id, result.index);
        return result;
    }
    auto create(LayoutKind kind, NodeStyle style = {}) -> UiNodeRef {
        UiNodeRef result { owner_, entries_.len() };
        entries_.push({ {}, kind, Some(NodeStylePatch::all(style)) });
        return result;
    }
    // A detached subtree is retired at publish; eligible nodes take a new identity in the same storage.
    void recycle_detached(UiId root, bool reuse_storage = true) { recycled_.push({ root, reuse_storage }); }
    template <class T>
        requires rstd::Impled<T, Layout>
    void layout(UiNodeRef ref, T value) {
        if (auto target = entry(ref))
            target->layout = Some(detail::document_box<rstd::dyn<Layout>>(rstd::move(value)));
    }
    void style(UiNodeRef id, NodeStylePatch value) {
        if (auto target = entry(id))
            target->style = Some(rstd::move(value));
    }
    void style(UiNodeRef id, NodeStyle value) { style(id, NodeStylePatch::all(rstd::move(value))); }
    void layout_modifiers(UiNodeRef id, Vec<UiLayoutModifier> modifiers) {
        if (auto target = entry(id))
            target->layout_modifiers = Some(rstd::move(modifiers));
    }
    void claim_children(UiNodeRef id, const UiTreeOwner &owner) {
        if (auto target = entry(id))
            target->children_owner = Some(owner.permit());
    }
    void text(UiNodeRef id, UiTextValue value, const UiTextValue &before) {
        if (auto target = entry(id))
            target->before_text = Some(UiTextValue(before));
        text(id, rstd::move(value));
    }
    void image(UiNodeRef id, UiImageValue value, const UiImageValue &before) {
        auto target = entry(id);
        if (!target)
            return;
        target->before_image =
            Some(UiImageValue { before.data.is_some() ? Some(ImageData(*before.data)) : None<ImageData>(), before.fit, before.sampling, before.tint, before.radial });
        image(id, rstd::move(value));
    }
    void text(UiNodeRef id, UiTextValue value) {
        if (auto target = entry(id)) {
            if (measured_content_)
                (*measured_content_)->remove(id.index);
            target->text = Some(rstd::move(value));
        }
    }
    void image(UiNodeRef id, UiImageValue value) {
        if (auto target = entry(id)) {
            if (measured_content_)
                (*measured_content_)->remove(id.index);
            target->image = Some(rstd::move(value));
        }
    }
    void children(UiNodeRef id, Vec<UiNodeRef> values) {
        if (auto target = entry(id)) {
            if (target->child_patch) {
                error_ = Some(UiError::InvalidValue);
                return;
            }
            target->children = Some(rstd::move(values));
        }
    }
    void patch_children(UiNodeRef id, UiChildListPatch patch) {
        if (auto target = entry(id)) {
            if (target->children || target->child_patch) {
                error_ = Some(UiError::InvalidValue);
                return;
            }
            target->child_patch = Some(detail::document_box<ChildPatch>(ChildPatch { rstd::move(patch) }));
        }
    }
    void parent_data(UiNodeRef id, ParentData value) {
        if (auto target = entry(id))
            target->parent_data = Some(rstd::move(value));
    }
    void preserve_mount(UiNodeRef id) {
        if (auto target = entry(id))
            target->preserve_mount = true;
    }
    template <class T>
    void state(UiNodeRef id, T value, NodeStateKey key = {}) {
        auto target = entry(id);
        if (!target)
            return;
        if (node_state(target->states, key)) {
            error_ = Some(UiError::InvalidValue);
            return;
        }
        auto stored = Box<UiStoredState<T>>::make(rstd::move(value));
        target->states.push(
            { key, Box<UiNodeState>::from_raw(rstd::move(stored).into_raw().template cast<UiNodeState>()) });
    }
    template <class T>
    auto prepared_state(UiNodeRef id, NodeStateKey key = {}) -> T * {
        auto target = entry(id);
        if (!target)
            return nullptr;
        auto value = node_state(target->states, key);
        if (!value || value->type() != rstd::any::TypeId::of<T>())
            return nullptr;
        return &static_cast<UiStoredState<T> &>(*value).value;
    }
    void patch(UiNodeRef id, Box<UiStatePatch> value, NodeStateKey key = {}) {
        if (auto target = entry(id)) {
            for (const auto &previous : target->patches)
                if (previous.key == key) {
                    error_ = Some(UiError::InvalidValue);
                    return;
                }
            target->patches.push({ key, rstd::move(value) });
        }
    }
    void remove(UiId id) { removed_.push(UiId(id)); }
};
struct UiEditRetirement {
    virtual ~UiEditRetirement() = default;
};
struct UiCommitReport {
    Serial revision {};
    Vec<UiId> retired;
    usize created {}, updated {}, native_reused {};
    Option<Box<UiEditRetirement>> retirement;
};
} // namespace vui
