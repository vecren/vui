export module vui:scene.composition;
import :memory;
import :paint.display_list;
import :paint.layer;
using namespace rstd::prelude;

export namespace vui {
class Children {
    using Storage = rstd::sync::Arc<Vec<RenderId, ref<rstd::dyn<rstd::alloc::Allocator>>>>;
    Option<Storage> ids_;

  public:
    explicit Children(Vec<RenderId> ids = {});
    static auto from_owned(MemoryVector<RenderId> ids) -> Children;
    Children(const Children &other);
    auto operator=(const Children &other) -> Children &;
    Children(Children &&) = default;
    auto operator=(Children &&) -> Children & = default;
    auto values() const -> slice<RenderId> { return ids_ ? (*ids_)->as_slice() : slice<RenderId> {}; }
};

struct GraphicsLayerSlot {
    Index index;
    GraphicsLayerProperties properties;
    auto operator==(const GraphicsLayerSlot &) const -> bool = default;
};

class GraphicsLayers {
    using Storage = rstd::sync::Arc<Vec<GraphicsLayerSlot, ref<rstd::dyn<rstd::alloc::Allocator>>>>;
    Option<Storage> slots_;

  public:
    GraphicsLayers() = default;
    explicit GraphicsLayers(Vec<GraphicsLayerSlot> slots);
    static auto from_owned(MemoryVector<GraphicsLayerSlot> slots) -> GraphicsLayers;
    GraphicsLayers(const GraphicsLayers &other);
    GraphicsLayers(GraphicsLayers &&) = default;
    auto operator=(GraphicsLayers other) -> GraphicsLayers &;
    auto values() const -> slice<GraphicsLayerSlot> { return slots_ ? (*slots_)->as_slice() : slice<GraphicsLayerSlot> {}; }
    auto get(Index index) const -> const GraphicsLayerProperties *;
    auto operator==(const GraphicsLayers &other) const -> bool {
        return values() == other.values();
    }
    auto valid() const -> bool;
};

struct RenderProperties {
    Transform transform;
    Rect bounds;
    Clip clip;
    Scalar opacity { 1 };
    bool visible { true };
    Clip layout_clip;
    Color content_tint { 1, 1, 1, 1 };
    Color paint_color { 1, 1, 1, 1 };
    Transform layout_clip_transform;
    Transform clip_transform;
    Transform child_transform;
    // Keep independent child recordings even inside another retained subtree.
    bool retain_children {};
    GraphicsLayers graphics_layers;
    Clip layer_viewport_clip, layer_layout_clip;
    bool scroll_children {}; // The child transform carries a viewport translation.
    bool animated_transform {};
    auto valid() const -> bool;
    friend auto operator==(const RenderProperties &, const RenderProperties &) -> bool = default;
};
struct RenderNode {
    RenderId id;
    RenderProperties properties;
    DisplayList content;
    Children children;
    Serial properties_version {}, content_version {}, children_version {};
};
struct TransactionHeader {
    Serial session {}, base_revision {}, revision {}, ui_revision {};
};
enum class ApplyError {
    Session,
    Revision,
    InvalidId,
    StaleId,
    Duplicate,
    Missing,
    InvalidProperties,
    MissingChildrenOp,
    MultipleParents,
    Cycle,
    Root,
    Unreachable,
    Limit,
    Allocation
};
struct Applied {
    Serial session {}, revision {}, ui_revision {};
};
struct SubtreeReplay {
    Serial revision;
    bool local;
    Index depth;
    Index cost;
};
struct PropertyUpdate {
    RenderId id;
    RenderProperties value;
};
struct ContentUpdate {
    RenderId id;
    DisplayList value;
};
struct ChildrenUpdate {
    RenderId id;
    Children value;
};

class TransactionBuilder;
class RenderScene;
class RenderTransaction {
    struct Data {
        TransactionHeader header;
        MemoryVector<RenderNode> creates { memory_allocator(MemoryKind::Scene) };
        MemoryVector<PropertyUpdate> properties { memory_allocator(MemoryKind::Scene) };
        MemoryVector<ContentUpdate> contents { memory_allocator(MemoryKind::Scene) };
        MemoryVector<ChildrenUpdate> children { memory_allocator(MemoryKind::Scene) };
        MemoryVector<RenderId> deletes { memory_allocator(MemoryKind::Scene) };
        bool root_changed {};
        Option<RenderId> root;
    };
    rstd::sync::Arc<Data> data_;
    explicit RenderTransaction(Data data);
    friend class TransactionBuilder;
    friend class RenderScene;

  public:
    RenderTransaction(RenderTransaction &&) = default;
    auto operator=(RenderTransaction &&) -> RenderTransaction & = default;
    RenderTransaction(const RenderTransaction &) = delete;
    auto operator=(const RenderTransaction &) -> RenderTransaction & = delete;
    auto header() const -> TransactionHeader { return data_->header; }
};
class TransactionBuilder {
    RenderTransaction::Data data_;

  public:
    explicit TransactionBuilder(TransactionHeader header);
    void create(RenderId id, RenderProperties properties, DisplayList content, Children children = Children {});
    void properties(RenderId id, RenderProperties value);
    void content(RenderId id, DisplayList value);
    void children(RenderId id, Children value);
    void destroy(RenderId id);
    void root(Option<RenderId> value);
    auto finish() && -> RenderTransaction;
};

class RenderScene {
    static constexpr Index no_parent = ~Index {};
    static constexpr Index replay_cost_cap = 8193;
    struct Slot {
        Serial generation {};
        Option<RenderNode> node;
        Index parent { no_parent };
        // One for the node's display list and each child subtree that has queries.
        Index query_sources {};
        usize replay_inset {};
        Serial replay_revision {}, layer_revision {};
        // Sum the already capped child costs without capping the sum, so removals can recover.
        Serial child_replay_cost {};
        Index self_replay_cost { 1 }, replay_depth { 1 }, nonlocal_children {};
        bool content_local { true };
        bool marked {};

        auto matches(Serial value) const -> bool { return generation == value && node.is_some(); }
        auto has_frame_queries() const -> bool { return query_sources != 0; }
        auto replay() const -> SubtreeReplay {
            const auto cost = static_cast<Index>(
                rstd::cmp::min(Serial(self_replay_cost) + child_replay_cost, Serial(replay_cost_cap)));
            const bool local = content_local && !node->properties.retain_children &&
                               !node->properties.scroll_children && !node->properties.animated_transform &&
                               node->properties.opacity == 1 &&
                               !nonlocal_children && cost < replay_cost_cap;
            return { replay_revision, local, replay_depth, cost };
        }

        void prepare_content();

        auto replace_content(const DisplayList &content) -> DisplayList;
    };
    struct InvalidPatch {
        Index slot;
        ApplyError error;
    };
    struct ApplyScratch {
        MemoryVector<Slot> slots { memory_allocator(MemoryKind::Scene) };
        MemoryVector<unsigned char> touched { memory_allocator(MemoryKind::Scene) };
        MemoryVector<Index> queue { memory_allocator(MemoryKind::Scene) };
    };
    Serial session_, revision_ {}, ui_revision_ {};
    const Serial replay_identity_ { new_session() };
    Serial replay_revision_ {};
    Index limit_;
    MemoryVector<Slot> slots_ { memory_allocator(MemoryKind::Scene) };
    Option<ApplyScratch> scratch_;
    Option<RenderId> root_;
    MemoryVector<RenderId> content_changes_ { memory_allocator(MemoryKind::Scene) };
    Option<Serial> content_changes_base_;

    static auto resolve(MemoryVector<Slot> &slots, RenderId id, Serial session) -> RenderNode *;

    static auto missing_children_op(const RenderNode &node, const DisplayList &content) -> bool;

    static auto same_layer_pixels(const RenderProperties &before, const RenderProperties &after) -> bool;

    auto publish(TransactionHeader header, bool content_only = false) -> Result<Applied, ApplyError>;

    auto validate_patches(const auto &patches, auto invalid_value, Option<InvalidPatch> &invalid) -> Option<ApplyError> {
        usize marked {};
        Option<ApplyError> error;
        for (const auto &patch : patches) {
            auto id = patch.id;
            if (!id.valid() || id.session != session_) {
                error = Some(ApplyError::InvalidId);
                break;
            }
            if (usize(id.slot) >= slots_.len()) {
                error = Some(ApplyError::Missing);
                break;
            }
            auto &slot = slots_[usize(id.slot)];
            if (slot.marked) {
                error = Some(ApplyError::Duplicate);
                break;
            }
            if (!slot.matches(id.generation)) {
                error = Some(ApplyError::StaleId);
                break;
            }
            slot.marked = true;
            ++marked;
            // The structural validator reports value errors in slot order.
            if (auto value_error = invalid_value(*slot.node, patch.value);
                value_error && (!invalid || id.slot < invalid->slot))
                invalid = Some(InvalidPatch { id.slot, *value_error });
        }
        for (usize i {}; i < marked; ++i)
            slots_[usize(patches[i].id.slot)].marked = false;
        return error;
    }

    void propagate_frame_queries(Index index, bool added);

    void propagate_replay(Index index, SubtreeReplay before, Serial revision, bool layer_pixels_changed = true);

    auto apply_incremental(const RenderTransaction::Data &data) -> Result<Applied, ApplyError>;

    auto apply_to(const RenderTransaction &transaction, bool reset) -> Result<Applied, ApplyError>;

    auto find_slot(RenderId id) const -> const Slot * {
        if (!id.valid() || id.session != session_ || usize(id.slot) >= slots_.len())
            return nullptr;
        const auto &slot = slots_[usize(id.slot)];
        return slot.matches(id.generation) ? &slot : nullptr;
    }

  public:
    explicit RenderScene(Serial session, Index node_limit = 1'000'000);
    ~RenderScene();
    RenderScene(const RenderScene &) = delete;
    auto operator=(const RenderScene &) -> RenderScene & = delete;
    auto session() const -> Serial { return session_; }
    auto replay_identity() const -> Serial { return replay_identity_; }
    auto revision() const -> Serial { return revision_; }
    auto ui_revision() const -> Serial { return ui_revision_; }
    auto root() const -> Option<RenderId> { return root_; }
    // Borrowed until the next successful apply or reset.
    auto content_changes_since(Serial revision) const [[clang::lifetimebound]] -> Option<slice<RenderId>>;
    // Borrowed until the next successful apply or reset; frame plans retain their own data.
    auto get(RenderId id) const -> const RenderNode * {
        const auto *slot = find_slot(id);
        return slot ? &*slot->node : nullptr;
    }
    auto subtree_has_frame_queries(RenderId id) const -> bool {
        const auto *slot = find_slot(id);
        return slot && slot->has_frame_queries();
    }
    auto replay_subtree(RenderId id) const -> Option<SubtreeReplay> {
        const auto *slot = find_slot(id);
        return slot ? Some(slot->replay()) : None<SubtreeReplay>();
    }
    class NodeView {
        const Slot *slot_;
        const RenderNode *node_;
        explicit NodeView(const Slot *slot) : slot_(slot), node_(slot ? &*slot->node : nullptr) {}
        friend class RenderScene;

      public:
        explicit operator bool() const { return node_ != nullptr; }
        auto node() const -> const RenderNode & { return *node_; }
        auto has_frame_queries() const -> bool { return slot_->has_frame_queries(); }
        auto replay() const -> SubtreeReplay { return slot_->replay(); }
        auto layer_revision() const -> Serial { return slot_->layer_revision; }
        auto operations() const -> slice<DrawOp> {
            const auto ops = node_->content.operations();
            const auto inset = slot_->replay_inset;
            return inset == usize() ? ops : ops.subslice(inset, ops.len() - inset - inset);
        }
    };
    // Like get(), the view is borrowed until the next successful apply or reset.
    auto read_node(RenderId id) const -> NodeView { return NodeView(find_slot(id)); }
    struct FrameNode {
        const RenderNode &node;
        slice<DrawOp> operations;
        bool subtree_has_queries;
    };
    auto frame_node(RenderId id) const -> Option<FrameNode>;
    auto apply(const RenderTransaction &transaction) -> Result<Applied, ApplyError>;
    auto reset(const RenderTransaction &snapshot) -> Result<Applied, ApplyError>;
};
} // namespace vui
