export module vui:semantics;
import :types;
import :input.protocol;
import :input.router;
import :document.interface;
import :node.state;
using namespace rstd::prelude;

export namespace vui {
enum class SemanticsRole {
    Generic,
    Text,
    Button,
    Slider,
    TextField,
    ScrollArea,
    Dialog,
    Switch,
    Image,
    RadioButton,
    Checkbox,
    ProgressBar,
    Tab,
    TabList,
    Link,
    ComboBox
};

enum class SemanticsLiveRegion { None,
                                 Polite,
                                 Assertive };

struct SemanticsCollection {
    Option<Index> rows, columns;
    bool horizontal {};
    friend auto operator==(const SemanticsCollection &, const SemanticsCollection &) -> bool = default;
};

struct SemanticsProgress {
    Scalar minimum {}, maximum { 1 };
    Option<Scalar> value;
    friend auto operator==(const SemanticsProgress &, const SemanticsProgress &) -> bool = default;
};

struct SemanticsProperties {
    SemanticsRole role {};
    String label, value;
    unsigned actions {};
    bool merge_descendants {};
    Option<bool> checked;
    Option<SemanticsCollection> collection;
    bool exclude_subtree {};
    Option<SemanticsProgress> progress;
    bool indeterminate {};
    Option<bool> selected;
    Option<SemanticsPosition> collection_position;
    bool password {};
    Option<bool> expanded;
    SemanticsLiveRegion live_region {};
    String long_press_label;

    auto clone() const -> SemanticsProperties {
        return { role, label.clone(), value.clone(), actions, merge_descendants, checked, collection, exclude_subtree, progress, indeterminate, selected, collection_position, password, expanded, live_region, long_press_label.clone() };
    }
};

struct SemanticsPatch {
    Option<SemanticsRole> role;
    Option<String> label, value;
    unsigned actions {};
    bool merge_descendants {};
    Option<bool> checked;
    Option<SemanticsCollection> collection;
    Option<bool> exclude_subtree;
    Option<SemanticsProgress> progress;
    Option<bool> indeterminate, selected;
    Option<SemanticsPosition> collection_position;
    Option<bool> password, expanded;
    Option<SemanticsLiveRegion> live_region;
    Option<String> long_press_label;

    auto clone() const -> SemanticsPatch;
    friend auto operator==(const SemanticsPatch &, const SemanticsPatch &) -> bool;
};

enum class SemanticsMerge { Merge,
                            Replace,
                            ClearAndSet };

struct SemanticsId {
    UiId node;
    Serial mount_generation {};
    Serial text_links_revision {};
    Option<Serial> text_link;
    friend auto operator==(const SemanticsId &, const SemanticsId &) -> bool = default;
};

struct SemanticsNode {
    SemanticsId id;
    Option<SemanticsId> parent;
    Rect bounds;
    SemanticsProperties properties;
    bool enabled {}, focused {};
};

class SemanticsSnapshot {
    rstd::sync::Arc<Vec<SemanticsNode>> data_;
    explicit SemanticsSnapshot(Vec<SemanticsNode> nodes)
        : data_(rstd::sync::Arc<Vec<SemanticsNode>>::make(rstd::move(nodes))) {}
    friend class Semantics;

  public:
    SemanticsSnapshot() : SemanticsSnapshot(Vec<SemanticsNode> {}) {}
    SemanticsSnapshot(const SemanticsSnapshot &other) : data_(other.data_.clone()) {}
    auto operator=(const SemanticsSnapshot &other) -> SemanticsSnapshot & {
        if (this != &other)
            data_ = other.data_.clone();
        return *this;
    }
    SemanticsSnapshot(SemanticsSnapshot &&) = default;
    auto operator=(SemanticsSnapshot &&) -> SemanticsSnapshot & = default;
    auto nodes() const -> slice<SemanticsNode> { return data_->as_slice(); }
    auto get(SemanticsId id) const -> const SemanticsNode *;
};

class Semantics {
    UiDocument &document_;
    EventRouter &input_;
    friend class UiSession;
    Semantics(UiDocument &document, EventRouter &input) : document_(document), input_(input) {}
    auto set_impl(UiId, SemanticsProperties, bool defaults) -> Result<empty, UiError>;

  public:
    Semantics(const Semantics &) = delete;
    auto operator=(const Semantics &) -> Semantics & = delete;
    auto set(UiId id, SemanticsProperties properties) -> Result<empty, UiError>;
    auto set_default(UiId id, SemanticsProperties properties) -> Result<empty, UiError>;
    auto set_long_press(UiId id, BindingGuard action, bool enabled) -> Result<empty, UiError>;
    auto clear(UiId id) -> Result<empty, UiError>;
    auto set_modifier(UiId id, NodeStateKey role, SemanticsPatch patch, SemanticsMerge merge) -> Result<empty, UiError>;
    auto clear_modifier(UiId id, NodeStateKey role) -> Result<empty, UiError>;
    auto has_modifier_contributions(UiId id) const -> bool;
    void set_modifier_order(UiId id, slice<NodeStateKey> roles);
    auto snapshot() const -> SemanticsSnapshot;
    auto perform(SemanticsId id, SemanticsAction action, Option<SemanticsPosition> position = {})
        -> Result<bool, InputError>;
};
} // namespace vui
