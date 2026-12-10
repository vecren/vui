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
auto ui_edit_operation_name(UiEditOperation operation) -> ref<str>;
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
    explicit UiTextValue(ref<str> text = ""_str);
    UiTextValue(const UiTextValue &other);
    UiTextValue(UiTextValue &&) = default;
    auto operator=(UiTextValue other) -> UiTextValue &;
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
    rstd::rc::Rc<UiNodeState> value;

    template <class T>
    UiNodeStateSlot(NodeStateKey role, T &&source)
        : key(role), value(rstd::rc::make_rc_as_in<UiNodeState, UiStoredState<rstd::mtp::rm_cvf<T>>>(
                         detail::document_allocator(), rstd::forward<T>(source))) {}
    UiNodeStateSlot(const UiNodeStateSlot &) = delete;
    UiNodeStateSlot(UiNodeStateSlot &&) = default;
    auto operator=(UiNodeStateSlot &&) -> UiNodeStateSlot & = default;
};
struct UiNodeStateUpdate {
    NodeStateKey key;
    Box<UiStatePatch> value;
};
auto node_state(detail::DocumentVector<UiNodeStateSlot> &slots, NodeStateKey key) -> UiNodeState *;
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
    void retain(usize first, usize count);
    void insert(UiNodeRef child);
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
        auto get(UiId id) const -> Option<usize>;
        void insert(UiId id, usize index);
    };
    detail::DocumentVector<Entry> entries_;
    EntryIndex indices_;
    detail::DocumentVector<UiId> removed_;
    struct Recycle {
        UiId root;
        bool reuse_storage;
    };
    detail::DocumentVector<Recycle> recycled_;
    UiTreeAccess access_;
    struct FreshContent {
        Option<detail::DocumentBox<DocumentTextContent>> text;
        Option<detail::DocumentBox<DocumentImageContent>> image;
    };
    using FreshContentMap = detail::DocumentMap<usize, FreshContent>;
    mutable Option<detail::DocumentBox<FreshContentMap>> measured_content_;
    Serial owner_ { new_session() };
    Option<UiError> error_;
    auto entry(UiNodeRef ref) -> Entry *;
    friend class UiDocument;

  public:
    explicit UiEditBatch(UiTreeAccess access = {});
    UiEditBatch(UiEditBatch &&);
    auto operator=(UiEditBatch &&) -> UiEditBatch &;
    ~UiEditBatch();
    auto existing_id(UiNodeRef ref) const -> Option<UiId>;
    auto existing(UiId id) -> UiNodeRef;
    auto create(LayoutKind kind, NodeStyle style = {}) -> UiNodeRef;
    // A detached subtree is retired at publish; eligible nodes take a new identity in the same storage.
    void recycle_detached(UiId root, bool reuse_storage = true);
    template <class T>
        requires rstd::Impled<T, Layout>
    void layout(UiNodeRef ref, T value) {
        if (auto target = entry(ref))
            target->layout = Some(detail::document_box<rstd::dyn<Layout>>(rstd::move(value)));
    }
    void style(UiNodeRef id, NodeStylePatch value);
    void style(UiNodeRef id, NodeStyle value);
    void layout_modifiers(UiNodeRef id, Vec<UiLayoutModifier> modifiers);
    void claim_children(UiNodeRef id, const UiTreeOwner &owner);
    void text(UiNodeRef id, UiTextValue value, const UiTextValue &before);
    void image(UiNodeRef id, UiImageValue value, const UiImageValue &before);
    void text(UiNodeRef id, UiTextValue value);
    void image(UiNodeRef id, UiImageValue value);
    void children(UiNodeRef id, Vec<UiNodeRef> values);
    void patch_children(UiNodeRef id, UiChildListPatch patch);
    void parent_data(UiNodeRef id, ParentData value);
    void preserve_mount(UiNodeRef id);
    template <class T>
    void state(UiNodeRef id, T value, NodeStateKey key = {}) {
        auto target = entry(id);
        if (!target)
            return;
        if (node_state(target->states, key)) {
            error_ = Some(UiError::InvalidValue);
            return;
        }
        target->states.emplace_back(key, rstd::move(value));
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
    void patch(UiNodeRef id, Box<UiStatePatch> value, NodeStateKey key = {});
    void remove(UiId id);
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
