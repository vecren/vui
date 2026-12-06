export module vui:document.interface;
import :document.memory;
import :scene.composition;
import :node.types;
import :node.ownership;
import :node.state;
import :node.style_patch;
import :animation.types;
import :layout.types;
import :diagnostics;
import :binding.scope;
import :binding.signal;
import :layout.protocol;
import :layout.parent_data;
import :paint.protocol;
import :modifier.protocol;
import :motion.properties;
import :state.targets;
import :document.edit;
import :document.snapshot;
import :document.layout;
import :document.lifecycle;
import :document.text;
import :document.content;
import :document.animation;
import :document.tree;
import :document.phase;
import :document.subcomposition;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

export namespace vui {
class UiDocument {
  public:
    class PreparedEdit;

  private:
    friend class UiSession;
    friend class EventRouter;
    using GeometryObserver = DocumentGeometryObserver;
    using ViewportObserver = DocumentViewportObserver;
    using ViewportLayout = DocumentViewportLayout;
    using State = UiNodeState;
    template <class T>
    using StoredState = UiStoredState<T>;
    using Mutation = DocumentMutation;
    template <class F>
    using Deferred = DocumentDeferred<F>;
    using TextContent = DocumentTextContent;
    static auto format_changed(const TextContent &text, TextFormat format) -> bool;
    static void assign_format(TextContent &text, TextFormat format);
    static auto text_format(const TextContent &text) -> TextFormat;
    static auto merge_format(TextFormat current, TextFormat before, TextFormat value) -> TextFormat;
    using ImageContent = DocumentImageContent;
    using SceneContent = DocumentSceneContent;
    using AnimatedStyle = DocumentAnimatedStyle;
    using AnimationCallback = DocumentAnimationCallback;
    template <class F>
    using AnimationFunction = DocumentAnimationFunction<F>;
    using RunningAnimation = DocumentRunningAnimation;
    using AnimationCompletion = DocumentAnimationCompletion;
    using Node = DocumentNode;
    using Slot = DocumentSlot;
    Serial session_ { new_session() }, revision_ { 1 };
    UiWorkProbes *active_work_probes_ {};
    Option<Box<UiCollectTrace>> collect_trace_;
    detail::DocumentVector<Slot> slots_ { detail::document_allocator() };
    Option<UiUpdate> input_base_;
    detail::DocumentVector<UiId> deferred_paint_ { detail::document_allocator() };
    detail::DocumentVector<UiId> repaint_after_publish_ { detail::document_allocator() };
    Serial repaint_from_ {}, repaint_through_ {};
    void publish_repaints();
    detail::DocumentVector<UiId> input_changes_ { detail::document_allocator() };
    detail::DocumentMap<Index, usize> input_change_index_ = detail::DocumentMap<Index, usize>::make_in(detail::document_allocator());
    detail::DocumentSet<Index> changed_children_ = detail::DocumentSet<Index>::make_in(detail::document_allocator());
    void invalidate_children(UiId);
    auto input_snapshot_pending(const InputSnapshot &snapshot, Size viewport) const -> bool {
        return viewport != viewport_ || layout_dirty_ || !frame_current(snapshot.revision()) ||
               snapshot.input_eligibility_revision() != input_eligibility_revision_ || binding_cleanup_pending();
    }
    static constexpr Serial input_eligibility_capacity = 256;
    Serial input_eligibility_revision_ {};
    Serial destruction_revision_ {};
    detail::DocumentVector<UiId> input_eligibility_history_ { detail::document_allocator() };
    detail::DocumentSet<Index> stacking_changes_ = detail::DocumentSet<Index>::make_in(detail::document_allocator());
    bool visual_full_dirty_ { true };
    detail::DocumentVector<UiId> weak_binding_nodes_ { detail::document_allocator() };
    detail::DocumentMap<Index, UiId> disconnected_nodes_ = detail::DocumentMap<Index, UiId>::make_in(detail::document_allocator());
    bool bindings_closed_swept_ {};
    detail::DocumentVector<UiId> subcomposition_nodes_ { detail::document_allocator() };
    bool subcomposition_dispatching_ {};
    Option<UiId> root_;
    bool layout_dirty_ { true }, layout_active_ {}, layout_again_ {};
    Serial layout_revision_ {};
    detail::DocumentVector<UiId> pending_layout_ { detail::document_allocator() };
    Option<UiId> layout_requester_;
    Serial layout_work_ {};
    DocumentLayoutDiagnostics layout_diagnostics_;
    Size viewport_;
    Option<Box<TextService>> text_service_;
    Option<Size> default_text_line_size_;
    bool observes_default_text_line_size_ {};
    void measure_default_text_line_size();
    detail::DocumentVector<RunningAnimation> animations_ { detail::document_allocator() };
    detail::DocumentVector<AnimationCompletion> animation_completions_ { detail::document_allocator() };
    Vec<AnimationEvent> animation_events_;
    Option<Serial> animation_time_;
    Serial next_animation_ { 1 };
    usize dispatching_animation_count_ {};
    bool animation_dispatching_ {}, animations_closed_ {};
    UpdateStats stats_;
    UpdateStats input_stats_;
    bool updating_ {}, painting_ {};
    BindingRegistry bindings_;
    Binding lease_owner_ { bindings_.make() };
    detail::DocumentVector<rstd::rc::Weak<UiTargetState>> value_targets_ { detail::document_allocator() };
    detail::DocumentVector<UiId> observed_viewports_ { detail::document_allocator() };
    bool pending_viewports_ {};
    struct TextLayoutObserver {
        UiId target;
        Signal<void(const Option<TextLayout> &)> changed;
        BindingGuard subscriber;
        Option<Serial> published;
        Serial mount {};
        bool initialized {};
        explicit TextLayoutObserver(UiId id) : target(id) {}
    };
    detail::DocumentVector<Rc<TextLayoutObserver>> text_layout_observers_ { detail::document_allocator() };
    Serial observed_text_revision_ {}, observed_text_layout_revision_ {};
    bool pending_text_layouts_ {};
    auto dispatch_text_layout_callbacks(const UiUpdate &snapshot) -> Result<empty, UiError>;
    struct GeometryObservations {
        struct NodeKey {
            UiId id;
            friend auto operator<(NodeKey a, NodeKey b) -> bool {
                return a.id.slot != b.id.slot ? a.id.slot < b.id.slot : a.id.generation < b.id.generation;
            }
        };
        enum Role : unsigned { Endpoint = 1,
                               Ancestor = 2,
                               ModifierEndpoint = 4,
                               ModifierAncestor = 8 };
        using Subscribers = rstd::collections::HashMap<Serial, unsigned>;
        rstd::collections::HashMap<Serial, Rc<GeometryObserver>> observers;
        rstd::collections::BTreeMap<NodeKey, Subscribers> by_node;
        rstd::collections::BTreeMap<Serial, bool> pending;
        Option<UiUpdate> base;
        Serial next { 1 };
        bool stale {};

        void unindex(Serial key, GeometryObserver &observer);
        void index(Serial key, GeometryObserver &observer, const UiUpdate &snapshot);
        void remove(Serial key);
        void invalidate(const UiUpdate &snapshot);
    } geometry_;
    Serial next_lease_ { 1 };
    detail::DocumentVector<PaintDiagnostic> paint_diagnostics_ { detail::document_allocator() };
    UpdateTimings *active_timings_ {};
    Option<UpdateTimings> last_timings_;
    bool routing_ {}, draining_ {}, evaluating_ {}, editing_ {};
    Serial rejected_cleanups_ {};
    DocumentPhaseTransaction *phase_transaction_ {};
    detail::DocumentVector<UiPhaseDiagnostic> phase_diagnostics_ { detail::document_allocator() };
    detail::DocumentVector<rstd::rc::Weak<DocumentPhaseObservation>> phase_invalidations_ { detail::document_allocator() };
    Serial next_mutation_ { 1 };
    detail::DocumentVector<Box<Mutation>> mutations_ { detail::document_allocator() };

    void notify_targets();
    auto value_occupied(Node &node, UiValueProperty property) -> bool;
    auto write_text(UiId id, Node &node, String value, TextBoundaries boundaries = {}) -> bool;
    auto write_character_spacing(UiId id, Node &node, Scalar value) -> bool;
    auto write_text_color(UiId id, Node &node, Color value) -> bool;
    auto write_visible(UiId id, Node &node, bool value) -> bool;
    auto write_image(UiId id, Node &node, Option<ImageData> data,
                     Option<ImageResidentRequest> resident = {}) -> bool;
    template <class T>
    auto value_target(UiId id, UiValueProperty property) -> Result<UiPropertyTarget<T>, UiError> {
        auto node = resolve(id);
        if (!node)
            return Err(UiError::InvalidId);
        if ((property == UiValueProperty::Text && node->text.is_none()) ||
            (property == UiValueProperty::Image && node->image.is_none()))
            return Err(UiError::InvalidValue);
        value_targets_.retain([](const auto &weak) {
            return !weak.expired();
        });
        for (auto &weak : value_targets_) {
            auto target = weak.upgrade();
            if (target.is_some() && (*target)->node == id && (*target)->property == property)
                return Ok(UiPropertyTarget<T>(rstd::move(*target)));
        }
        if (value_targets_.len() >= usize(4096))
            return Err(UiError::Limit);
        auto target = rstd::rc::make_rc_in<UiTargetState>(detail::document_allocator(), UiTargetState {
            session_,
            id,
            property,
            lease_owner_.guard(),
            { true, mounted(id), node->mount_generation },
            {} });
        value_targets_.push(target.downgrade());
        return Ok(UiPropertyTarget<T>(rstd::move(target)));
    }

    void sweep_bindings();
    void track_binding(UiId id, const BindingGuard &guard);
    auto resolve(UiId id) const -> const Node * {
        if (!id.valid() || id.session != session_ || usize(id.slot) >= slots_.len())
            return nullptr;
        const auto &slot = slots_[usize(id.slot)];
        return slot.generation == id.generation && slot.node.is_some() ? &*slot.node : nullptr;
    }
    auto resolve(UiId id) -> Node * {
        return const_cast<Node *>(static_cast<const UiDocument &>(*this).resolve(id));
    }
    void dirty_measure(UiId id);
    void dirty_arrange(UiId id);
    auto observe_phase(UiId id, UiPhase phase) -> DocumentPhaseReadScope;
    void schedule_phase(Rc<DocumentPhaseObservation> observation);
    void apply_phase_invalidations();
    auto publish_phase_reads(DocumentPhaseTransaction &transaction) -> Option<UiError>;
    void discard_phase_reads(DocumentPhaseTransaction &transaction);
    void invalidate_input(UiId id);
    void invalidate_input_eligibility(UiId root);
    auto input_eligibility_revision() const -> Serial { return input_eligibility_revision_; }
    // An owned set of subtree roots in (since, through]; None requires checking every subscription.
    auto input_eligibility_changes_since(Serial since, Serial through) const -> Option<Vec<UiId>>;
    void input_style_changed(UiId id, const NodeStyle &before, const NodeStyle &after);
    void mark_layout_dirty(Option<UiId> target, const char *operation = __builtin_FUNCTION(), const char *modifier = "");
    void changed(bool layout, Option<UiId> target = {}, const char *operation = __builtin_FUNCTION(),
                 const char *modifier = "");
    void request_layout(UiId id);
    void apply_layout_requests();
    static auto effective_style(const Node &node, NodeStyle result) -> NodeStyle {
        if (node.animated.transform.is_some())
            result.transform = *node.animated.transform;
        if (node.animated.opacity.is_some())
            result.opacity = *node.animated.opacity;
        if (node.animated.width.is_some())
            result.layout.width = node.animated.width;
        if (node.animated.height.is_some())
            result.layout.height = node.animated.height;
        if (node.animated.background.is_some())
            result.background = *node.animated.background;
        return result;
    }
    static auto effective_style(const Node &node) -> NodeStyle { return effective_style(node, node.style); }
    static auto property_index(PresentationProperty property) -> unsigned { return static_cast<unsigned>(property); }
    auto property_occupied(Node &node, PresentationProperty property) -> bool {
        auto owner = node.property_owner[property_index(property)].upgrade();
        return owner.is_some() && owner->get()->active && owner->get()->owner.alive() &&
               (owner->get()->driver.is_none() || owner->get()->driver->alive());
    }
    auto children_access(UiId id, const UiTreeAccess &access) -> Result<empty, UiError>;
    auto relation_access(UiId id, const UiTreeAccess &access) -> Result<empty, UiError>;
    auto validate_style(Node &node, const NodeStylePatch &patch) -> Result<NodeStyle, UiError>;
    void style_changed(UiId id, Node &node, const NodeStyle &base);
    void revoke_property(Node &node, PresentationProperty property);
    auto read_property(UiId id, Node &node, PresentationProperty property, bool base = false) -> PropertyWrite;
    auto valid_property(const PropertyWrite &write, const Node &node) const -> bool;
    void apply_property(Node &node, const PropertyWrite &write);
    auto animation_index(AnimationId id) const -> Option<usize>;
    auto animation_reservations() const -> usize;
    void apply_overlay(UiId id, Node &node, AnimationProperty property, const AnimationValue *value);
    void end_animation(usize index, AnimationEndReason reason, bool clear_overlay = true);
    void detach_animations(UiId id);
    auto start_animation(UiId id, AnimationProperty property, AnimationValue to, AnimationOptions options)
        -> Result<AnimationId, AnimationError>;
    void remount(UiId id, slice<UiId> preserved = {});
    static auto limit(Scalar value, Scalar maximum) -> Scalar {
        return value < 0 ? 0 : value > maximum ? maximum
                                               : value;
    }
    static auto constrain(Scalar value, Option<Scalar> maximum) -> Scalar {
        return maximum.is_some() ? limit(value, *maximum) : value;
    }
    static auto inset(Option<Scalar> value, Scalar padding) -> Option<Scalar> {
        return value.is_some() ? Some(limit(*value - 2 * padding, *value)) : None<Scalar>();
    }
    auto mounted(UiId id) const -> bool;
    static auto viewport_offset(const ViewportLayout &view, Point requested) -> Point {
        if (view.metrics.boundary == ViewportBoundary::Clamped)
            return { limit(requested.x, view.metrics.maximum.x), limit(requested.y, view.metrics.maximum.y) };
        return { view.axes.horizontal ? requested.x : 0, view.axes.vertical ? requested.y : 0 };
    }
    static void clamp_viewport(ViewportLayout &view) {
        view.metrics.offset = viewport_offset(view, view.requested);
        view.requested = view.metrics.offset;
    }
    static auto intersection(Option<Scalar> a, Option<Scalar> b) -> Option<Scalar> {
        if (a.is_none())
            return b;
        if (b.is_none())
            return a;
        return Some(*a < *b ? Scalar(*a) : Scalar(*b));
    }
    static auto maximum(Scalar a, Scalar b) -> Scalar { return a > b ? a : b; }
    static auto bounded(Scalar value, Scalar minimum, Option<Scalar> maximum) -> Scalar {
        return constrain(value < minimum ? minimum : value, maximum);
    }
    auto layout_failure(UiId id, LayoutIssue issue, UiError error = UiError::LayoutFailed) -> Option<UiError>;
    struct MeasureContext;
    struct MeasureDraft;
    struct StagedText {
        Option<TextContent> value;
        bool links_only {};
    };
    auto stage_text(Node &, const UiEditBatch::Entry &) -> Result<StagedText, UiError>;
    auto stage_image(Node &, const UiEditBatch::Entry &) -> Result<Option<ImageContent>, UiError>;
    static auto inspect_child_patch(const UiChildListPatch &, slice<UiId>, detail::DocumentVector<u8> &)
        -> Result<usize, UiError>;
    struct EditMeasureView {
        struct Entry {
            LayoutKind kind;
            NodeStyle style;
            detail::DocumentVector<UiId> children { detail::document_allocator() };
            Option<detail::DocumentBox<TextContent>> text;
            Option<detail::DocumentBox<ImageContent>> image;
            const TextContent *fresh_text {};
            const ImageContent *fresh_image {};
            const Vec<UiLayoutModifier> *modifiers {};
            bool mount_unchanged {};
        };
        UiEditBatch::EntryIndex indices;
        detail::DocumentVector<Entry> entries { detail::document_allocator() };
        UiId root;
    };
    bool measuring_edit_ {};
    auto stage_measure_view(const UiEditBatch &, UiNodeRef, EditMeasureView &) -> Result<empty, UiError>;
    auto measure_edit_impl(const UiEditBatch &, UiNodeRef, LayoutConstraints, bool content_only) -> Result<Size, UiError>;
    struct ArrangeContext;
    struct ModifierMeasure;
    struct ModifierArrange;
    struct ModifierDraw;
    auto measure_content(UiId, LayoutConstraints, bool intrinsic) -> Result<Size, UiError>;
    template <bool Draft>
    auto measure_content_impl(UiId, LayoutConstraints, bool intrinsic, MeasureDraft *) -> Result<Size, UiError>;
    auto measure_modifier(UiId, usize, LayoutConstraints, bool intrinsic) -> Result<Size, UiError>;
    auto arrange_content(UiId, Size, Scalar, Transform = {}) -> Option<UiError>;
    auto arrange_modifier(UiId, usize, Size, Transform) -> Option<UiError>;
    auto paint_content(UiId, Node &, DisplayListRecorder &, bool &) -> Option<UiError>;
    auto paint_modifier(UiId, Node &, usize, DisplayListRecorder &, Transform, bool &) -> Option<UiError>;
    auto register_modifier(UiId, NodeStateKey, BindingGuard, Box<ModifierReceiver>, bool input_position, bool observe_layout)
        -> Result<empty, UiError>;
    auto install_subcomposition(UiId, Rc<DocumentSubcomposition>) -> Result<empty, UiError>;
    Vec<UiId> layout_subcomposition_staged_;
    Serial layout_subcomposition_attempt_ {};
    bool layout_measuring_root_ {};
    auto require_subcomposition(UiId, LayoutConstraints) -> Result<Option<Size>, UiError>;
    auto require_measurement_subcomposition(UiId, LayoutMeasurements) -> Result<empty, UiError>;
    auto bind_subcomposition_receiver(UiId, Box<rstd::dyn<rstd::FnMut<Result<empty, UiError>(SubcompositionRequest)>>>,
                                      bool measurement_driven) -> Result<SubcompositionLease, UiError>;
    void report_subcomposition_limit();
    void close_subcompositions();
    auto measure(UiId id, LayoutConstraints available) -> Option<UiError>;
    auto measure_intrinsic(UiId, LayoutConstraints) -> Result<Size, UiError>;
    auto measure_node(UiId, LayoutConstraints, bool intrinsic) -> Result<Size, UiError>;
    template <bool Draft>
    auto measure_node_impl(UiId, LayoutConstraints, bool intrinsic, MeasureDraft *) -> Result<Size, UiError>;
    static auto aligned_offset(Scalar remaining, Alignment align) -> Scalar {
        return align == Alignment::Center ? remaining / 2 : align == Alignment::End ? remaining
                                                                                    : 0;
    }
    static auto aligned_position(Point origin, Size available, Size measured, const LayoutStyle &style) -> Point {
        return { origin.x + aligned_offset(available.width - measured.width, style.horizontal),
                 origin.y + aligned_offset(available.height - measured.height, style.vertical) };
    }
    auto arrange(UiId id, Rect slot, Option<LayoutPlacement> mapped = {},
                 Option<DocumentCrossAlignment> cross_alignment = {}) -> Option<UiError>;
    static auto text_origin(const Node &node) -> Point {
        const auto &text = **node.text;
        auto bounds = text.layout->logical_bounds();
        // Explicit alignment keeps the request box origin when content overflows it.
        auto aligned = text.width.is_some() && text.alignment != TextAlignment::Natural;
        auto padding = node.modifiers.is_empty() ? node.style.layout.padding : Scalar(0);
        return { padding - (aligned ? 0 : bounds.x), padding - bounds.y };
    }
    static auto place_image_content(const Node &node) -> Option<ImagePlacement>;
    auto paint(UiId id, Node &node) -> Option<UiError>;
    static auto resolved_content_geometry(const Node &) -> ModifierGeometry;
    auto make_visual(UiId id, const Node &node, const Node *parent, bool include_geometry = true,
                     const UiVisual *previous = nullptr, detail::DocumentVector<UiId> *inverse_changes = nullptr)
        -> Result<UiVisual, UiError>;
    void publish_input_transforms(slice<UiId> inverse_changes);
    auto collect(UiId id, const Node *parent, UiUpdate::Data &output, detail::DocumentVector<UiId> &inverse_changes,
                 detail::DocumentVector<UiId> *deferred_paint) -> Option<UiError>;
    void erase(UiId id, PreparedEdit *rebind = nullptr);

  public:
    class ReadScope {
        UiDocument *document_;
        friend class UiDocument;
        explicit ReadScope(UiDocument &value) : document_(&value) {}

      public:
        ReadScope(const ReadScope &) = delete;
        ReadScope(ReadScope &&other) : document_(rstd::exchange(other.document_, nullptr)) {}
        ~ReadScope() {
            if (document_)
                document_->evaluating_ = false;
        }
    };
    auto acquire_read() -> Result<ReadScope, UiError>;
    auto acquire_layout_read() -> Result<ReadScope, UiError>;
    auto observe_layout_composition(state::GraphView) -> Result<state::ObservationBatch, state::StateError>;
    class PreparedEdit {
        struct Entry {
            UiId id;
            LayoutKind kind { LayoutKind::Item };
            Option<Node> fresh;
            Option<NodeStyle> style;
            Option<detail::DocumentBox<TextContent>> text;
            bool text_links_only {};
            Option<detail::DocumentBox<ImageContent>> image;
            detail::DocumentVector<UiId> children { detail::document_allocator() };
            Option<UiId> parent;
            Option<ParentData> parent_data;
            bool relation_changed {}, children_changed {}, created {}, updated {};
            bool preserve_mount {}, remount_required {}, premeasured {};
            bool reuse_storage {};
            Option<usize> rebound_content;
            detail::DocumentVector<UiNodeStateSlot> states { detail::document_allocator() };
            detail::DocumentVector<UiNodeStateUpdate> patches { detail::document_allocator() };
            struct StateType {
                NodeStateKey key;
                rstd::any::TypeId type;
            };
            detail::DocumentVector<StateType> state_types { detail::document_allocator() };
            Option<UiTreePermit> children_owner;
            Option<NodeStyle> previous_style;
            Option<ScrollAxes> axes;
            Option<ViewportLayoutOptions> viewport_layout;
            Option<detail::DocumentBox<rstd::dyn<Layout>>> layout;
            Option<BindingGuard> previous_layout_binding;
            bool layout_changed {};
        };
        struct Retirement final : UiEditRetirement {
            detail::DocumentVector<Entry> entries { detail::document_allocator() };
        };
        Serial session_ {}, base_ {}, batch_ {};
        BindingGuard lifetime_;
        UiTreeAccess access_;
        UiDocument *document_ {};
        detail::DocumentVector<Entry> entries_ { detail::document_allocator() };
        UiEditBatch::EntryIndex indices_;
        Vec<UiId> retired_;
        detail::DocumentVector<UiId> recycled_ { detail::document_allocator() };
        detail::DocumentVector<TextContent> rebound_text_ { detail::document_allocator() };
        detail::DocumentVector<ImageContent> rebound_image_ { detail::document_allocator() };
        detail::DocumentVector<UiId> preserved_ { detail::document_allocator() };
        usize slots_ {}, reuse_count_ {};
        Option<Box<Retirement>> retirement_;
        friend class UiDocument;
        PreparedEdit() = default;
        auto lookup(UiId id) -> Entry * {
            auto index = indices_.get(id);
            return index ? &entries_[*index] : nullptr;
        }

      public:
        PreparedEdit(const PreparedEdit &) = delete;
        PreparedEdit(PreparedEdit &&) = default;
        auto operator=(PreparedEdit &&) -> PreparedEdit & = default;
        auto id(UiNodeRef ref) const -> UiId {
            return ref.batch == batch_ && ref.index < entries_.len() ? entries_[ref.index].id : UiId {};
        }
        auto retired() const -> slice<UiId> { return retired_.as_slice(); }
        auto state_type(UiNodeRef ref, NodeStateKey key = {}) const -> Option<rstd::any::TypeId> {
            if (ref.batch == batch_ && ref.index < entries_.len())
                for (const auto &state : entries_[ref.index].state_types)
                    if (state.key == key)
                        return Some(rstd::any::TypeId(state.type));
            return None();
        }
        auto children(UiNodeRef ref) const -> slice<UiId> {
            return ref.batch == batch_ && ref.index < entries_.len() ? entries_[ref.index].children.as_slice()
                                                                     : slice<UiId> {};
        }
        auto viewport_layout(UiId id, ScrollAxes axes, Option<ViewportLayoutOptions> options = {})
            -> Result<empty, UiError> {
            auto entry = lookup(id);
            if (!entry)
                return Err(UiError::InvalidId);
            if (entry->kind != LayoutKind::Viewport)
                return Err(UiError::InvalidValue);
            entry->axes = Some(axes);
            if (options)
                entry->viewport_layout = options;
            return Ok(empty {});
        }
        auto viewport_axes(UiId id, ScrollAxes axes) -> Result<empty, UiError> { return viewport_layout(id, axes); }
        template <class T>
        auto state(UiNodeRef ref, T value, NodeStateKey key = {}) -> Result<empty, UiError> {
            if (!lifetime_.alive())
                return Err(UiError::Cancelled);
            if (ref.batch != batch_ || ref.index >= entries_.len())
                return Err(UiError::InvalidId);
            auto &entry = entries_[ref.index];
            if (state_type(ref, key).is_some())
                return Err(UiError::InvalidValue);
            if (!entry.reuse_storage) {
                auto node = entry.fresh.is_some() ? &*entry.fresh : document_->resolve(entry.id);
                if (!node)
                    return Err(UiError::InvalidId);
                node->states.reserve(entry.states.len() + usize(1));
            }
            auto stored = Box<UiStoredState<T>>::make(rstd::move(value));
            entry.states.push(
                { key, Box<UiNodeState>::from_raw(rstd::move(stored).into_raw().template cast<UiNodeState>()) });
            entry.state_types.push({ key, rstd::any::TypeId::of<T>() });
            return Ok(empty {});
        }
    };
    auto node_kind(const UiEditBatch &edit, UiNodeRef ref) -> Result<LayoutKind, UiError>;
    auto prepare(UiEditBatch edit) -> Result<PreparedEdit, UiEditError>;
    // Measures staged built-in layout without publishing the edit or recording layout observations.
    auto measure_prepared(const PreparedEdit &, UiNodeRef root, LayoutConstraints) -> Result<Size, UiError>;
    // Measures a built-in subtree of the batch without consuming it or allocating live node identities.
    auto measure_edit(const UiEditBatch &, UiNodeRef root, LayoutConstraints) -> Result<Size, UiError>;
    // Used when the live host already applied its own size and padding to the constraints.
    auto measure_edit_content(const UiEditBatch &, UiNodeRef root, LayoutConstraints) -> Result<Size, UiError>;
    auto publish(PreparedEdit edit) -> Result<UiCommitReport, UiError>;
    void notify_edit_targets() {
        if (!editing_ && !evaluating_)
            notify_targets();
    }
    class RouteScope {
        UiDocument *document_;
        friend class UiDocument;
        explicit RouteScope(UiDocument &document) : document_(&document) {}

      public:
        RouteScope(const RouteScope &) = delete;
        auto operator=(const RouteScope &) -> RouteScope & = delete;
        RouteScope(RouteScope &&other) : document_(rstd::exchange(other.document_, nullptr)) {}
        ~RouteScope() {
            if (document_)
                document_->routing_ = false;
        }
    };
    UiDocument() = default;
    ~UiDocument();
    UiDocument(const UiDocument &) = delete;
    auto operator=(const UiDocument &) -> UiDocument & = delete;
    auto session() const -> Serial { return session_; }
    auto collect_trace() -> UiCollectTrace * { return collect_trace_ ? &**collect_trace_ : nullptr; }
    auto enable_collect_trace() -> UiCollectTrace & {
        if (!collect_trace_)
            collect_trace_ = Some(Box<UiCollectTrace>::make());
        return **collect_trace_;
    }
    auto root() const -> Option<UiId> { return root_; }
    auto bindings() -> BindingRegistry & { return bindings_; }
    auto make_tree_owner() -> UiTreeOwner { return UiTreeOwner(session_, bindings_.make()); }
    auto claim_children(UiId id, const UiTreeOwner &owner) -> Result<empty, UiError>;
    auto claim_children(UiId id) -> Result<UiTreeOwner, UiError>;
    auto release_children(UiId id, const UiTreeOwner &owner) -> Result<empty, UiError>;
    auto lifetime() const -> BindingGuard { return lease_owner_.guard(); }
    auto paint_diagnostics() const -> slice<PaintDiagnostic> { return paint_diagnostics_.as_slice(); }
    auto invalidate_paint(UiId id) -> Result<empty, UiError>;
    auto invalidate_placement(UiId id) -> Result<empty, UiError>;
    auto phase_diagnostics() const -> slice<UiPhaseDiagnostic> { return phase_diagnostics_.as_slice(); }
    void clear_phase_observations();
    auto revision() const -> Serial { return revision_; }
    auto frame_repaint_pending(Serial revision) const -> bool {
        return revision == repaint_from_ && revision_ == repaint_through_ && input_base_ &&
               input_base_->revision() == revision && input_base_->data_->recorded;
    }
    auto frame_current(Serial revision) const -> bool { return revision == revision_ || frame_repaint_pending(revision); }
    auto binding_check_pending() const -> bool {
        return !weak_binding_nodes_.is_empty() || !disconnected_nodes_.is_empty() ||
               (!bindings_.open() && !bindings_closed_swept_);
    }
    auto binding_cleanup_pending() const -> bool;
    auto routing() const -> bool { return routing_ || evaluating_ || editing_; }
    auto can_route() const -> bool {
        return !routing_ && !draining_ && !animation_dispatching_ && !layout_active_ && !painting_ && !evaluating_ &&
               !editing_;
    }
    auto can_animate() const -> bool { return !layout_active_ && !painting_ && !evaluating_ && !editing_; }
    auto acquire_route() -> Result<RouteScope, UiError>;
    auto pending_mutations() const -> usize { return mutations_.len() + phase_invalidations_.len(); }
    auto cancel_mutations() -> Result<Vec<MutationResult>, UiError>;
    template <class F>
    auto defer(F callback) -> Result<Serial, UiError> {
        if (layout_active_ || painting_ || evaluating_ || editing_)
            return Err(UiError::Routing);
        if (mutations_.len() >= usize(1024))
            return Err(UiError::Limit);
        return defer_cleanup(rstd::move(callback));
    }
    // A receiver's final reference can be released while layout or paint still runs.
    template <class F>
    auto defer_cleanup(F callback) -> Result<Serial, UiError> {
        if (mutations_.len() >= usize(4096) || next_mutation_ == ~Serial {}) {
            if (rejected_cleanups_ != ~Serial {})
                ++rejected_cleanups_;
            return Err(UiError::Limit);
        }
        auto id = next_mutation_++;
        auto item = Box<Deferred<F>>::make(id, rstd::move(callback));
        mutations_.push(Box<Mutation>::from_raw(rstd::move(item).into_raw().template cast<Mutation>()));
        bindings_.wake();
        return Ok(id);
    }
    auto rejected_cleanup_count() const -> Serial { return rejected_cleanups_; }
    template <class F>
    auto defer(UiId target, BindingGuard guard, F callback) -> Result<Serial, UiError> {
        auto mount = mount_state(target);
        if (mount.is_err())
            return Err(mount.unwrap_err());
        auto generation = mount.unwrap().generation;
        return defer([target, generation, guard, callback = rstd::move(callback)](UiDocument &document) mutable -> Result<empty, UiError> {
            auto current = document.mount_state(target);
            if (!guard.alive() || current.is_err() || current.unwrap().generation != generation)
                return Err(UiError::Cancelled);
            return callback(document);
        });
    }
    template <class T, class F>
    auto defer(UiId target, BindingGuard guard, rstd::rc::Weak<T> receiver, F callback) -> Result<Serial, UiError> {
        auto mount = mount_state(target);
        if (mount.is_err())
            return Err(mount.unwrap_err());
        auto generation = mount.unwrap().generation;
        return defer([target, generation, guard, receiver = rstd::move(receiver), callback = rstd::move(callback)](UiDocument &document) mutable -> Result<empty, UiError> {
            auto current = document.mount_state(target);
            auto value = receiver.upgrade();
            if (!guard.alive() || value.is_none() || current.is_err() || current.unwrap().generation != generation)
                return Err(UiError::Cancelled);
            return callback(*value->get(), document);
        });
    }
    auto flush_mutations() -> Result<Vec<MutationResult>, UiError>;
    auto valid(UiId id) const -> bool {
        if (!id.valid() || id.session != session_ || usize(id.slot) >= slots_.len())
            return false;
        const auto &slot = slots_[usize(id.slot)];
        return slot.generation == id.generation && slot.node.is_some();
    }
    template <class T>
    auto attach_state(UiId id, T value, NodeStateKey key = {}) -> Result<empty, UiError> {
        if (routing_ || (layout_active_ || painting_ || evaluating_ || editing_))
            return Err(UiError::Routing);
        auto node = resolve(id);
        if (!node)
            return Err(UiError::InvalidId);
        if (node_state(node->states, key))
            return Err(UiError::InvalidValue);
        auto state = Box<StoredState<T>>::make(rstd::move(value));
        node->states.push({ key, Box<State>::from_raw(rstd::move(state).into_raw().template cast<State>()) });
        changed(false, Some(id));
        return Ok(empty {});
    }
    template <class T>
    auto state(UiId id, NodeStateKey key = {}) -> T * {
        auto node = resolve(id);
        auto state = node ? node_state(node->states, key) : nullptr;
        if (!state || state->type() != rstd::any::TypeId::of<T>())
            return nullptr;
        return &static_cast<StoredState<T> &>(*state).value;
    }
    template <class T>
    auto create(NodeStyle style = {}) -> Result<UiId, UiError> {
        if (routing_ || (layout_active_ || painting_ || evaluating_ || editing_))
            return Err(UiError::Routing);
        if (!style.valid() || (T::layout == LayoutKind::Viewport && style.clip.enabled))
            return Err(UiError::InvalidValue);
        usize index {};
        while (index < slots_.len() && (slots_[index].node.is_some() || slots_[index].generation == ~Serial {}))
            ++index;
        if (index.to_primitive() >= 1'000'000)
            return Err(UiError::Limit);
        if (index == slots_.len())
            slots_.push(Slot {});
        slots_[index].node = Some(Node(T::layout, style));
        if constexpr (T::layout == LayoutKind::Viewport)
            slots_[index].node->viewport = Some(detail::document_box<ViewportLayout>());
        if constexpr (T::layout == LayoutKind::Text)
            slots_[index].node->text = Some(detail::document_box<TextContent>());
        if constexpr (T::layout == LayoutKind::Image)
            slots_[index].node->image = Some(detail::document_box<ImageContent>());
        if constexpr (T::layout == LayoutKind::Scene)
            slots_[index].node->scene = Some(detail::document_box<SceneContent>());
        UiId id { session_, static_cast<Index>(index.to_primitive()), slots_[index].generation };
        changed(false, Some(id));
        return Ok(id);
    }
    auto parent_relation(UiId child) -> Result<Option<UiRelation>, UiError>;
    // The returned list is borrowed until the document is edited.
    auto child_ids(UiId parent) const [[clang::lifetimebound]] -> Result<slice<UiId>, UiError>;
    auto is_descendant(UiId root, UiId child) -> Result<bool, UiError>;
    auto child_relation(UiId parent, UiId child) -> Result<UiRelation, UiError>;
    auto attach(UiId parent, UiId child, const UiTreeAccess &access = {}) -> Result<empty, UiError>;
    template <class T>
    auto append(UiId parent, NodeStyle style = {}, const UiTreeAccess &access = {}) -> Result<UiId, UiError> {
        if (!valid(parent))
            return Err(UiError::InvalidId);
        auto allowed = children_access(parent, access);
        if (allowed.is_err())
            return Err(allowed.unwrap_err());
        auto result = create<T>(style);
        if (result.is_err())
            return result;
        auto id = result.unwrap();
        auto attached = attach(parent, id, access);
        if (attached.is_err()) {
            erase(id);
            return Err(attached.unwrap_err());
        }
        return Ok(id);
    }
    auto mount(UiId root) -> Result<empty, UiError>;
    auto detach(UiId id, const UiTreeAccess &access = {}) -> Result<empty, UiError>;
    auto destroy(UiId id, const UiTreeAccess &access = {}) -> Result<empty, UiError>;
    auto reorder(UiId parent, UiId child, usize destination, const UiTreeAccess &access = {}) -> Result<empty, UiError>;
    auto mount_state(UiId id) -> Result<UiMountState, UiError>;
    auto text_target(UiId id) -> Result<UiPropertyTarget<String>, UiError>;
    auto visible_target(UiId id) -> Result<UiPropertyTarget<bool>, UiError>;
    auto image_target(UiId id) -> Result<UiPropertyTarget<Option<ImageData>>, UiError>;
    template <class T>
    auto claim_value_writer(const UiPropertyTarget<T> &target) -> Result<UiValueWriter<T>, UiError> {
        if (layout_active_ || painting_ || evaluating_ || editing_)
            return Err(UiError::Routing);
        if (target.document() != session_ || !target.status().valid)
            return Err(UiError::InvalidId);
        auto node = resolve(target.node());
        if (target.state_->property == UiValueProperty::Visible &&
            property_occupied(*node, PresentationProperty::Visible))
            return Err(UiError::PropertyOwned);
        if (value_occupied(*node, target.state_->property))
            return Err(UiError::PropertyOwned);
        auto writer = rstd::rc::make_rc_in<UiValueWriterState>(detail::document_allocator(), target.state_);
        node->value_writer[unsigned(target.state_->property)] = writer.downgrade();
        return Ok(UiValueWriter<T>(rstd::move(writer)));
    }
    template <class T, class F>
    auto observe_target(UiPropertyTarget<T> target, F callback) -> Result<UiTargetSubscription, UiError> {
        if (target.document() != session_ || !target.status().valid)
            return Err(UiError::InvalidId);
        auto &state = *target.state_.get();
        state.observers.retain([](const auto &observer) {
            return observer->guard.alive();
        });
        if (state.observers.len() >= usize(4096))
            return Err(UiError::Limit);
        auto lifetime = bindings_.make();
        state.observers.push(rstd::rc::make_rc_in<UiTargetObserver>(detail::document_allocator(), UiTargetObserver {
            lifetime.guard(),
            Box<rstd::dyn<rstd::FnMut<void(UiTargetStatus)>>>::make(rstd::move(callback)) }));
        return Ok(rstd::move(lifetime));
    }
    auto apply_values(UiValueBatch batch) -> Result<usize, UiValueBatchError>;
    auto take_over(slice<PropertyKey> keys, TakeoverPolicy policy = TakeoverPolicy::PreserveCurrent)
        -> Result<PresentationLease, UiError>;
    auto write_presentation(PresentationLease &lease, const PresentationBatch &batch, Option<BindingGuard> driver = {})
        -> Result<empty, UiError>;
    auto set_presentation(const PresentationBatch &batch) -> Result<empty, UiError>;
    auto release_presentation(PresentationLease &lease, LeaseEndPolicy policy = LeaseEndPolicy::CommitCurrent)
        -> Result<empty, UiError>;
    auto base_style(UiId id) -> Result<NodeStyle, UiError>;
    auto resolved_style(UiId id) -> Result<NodeStyle, UiError>;
    // Capture recorded paint in the source parent's coordinates.
    auto capture_painted_subtree(UiId id, Index node_limit) -> Result<PaintedSubtree, UiError>;
    auto append_painted_subtree(UiId parent, PaintedSubtree snapshot) -> Result<UiId, UiError>;
    auto animate_transform(UiId id, Transform to, AnimationOptions options = {}) -> Result<AnimationId, AnimationError>;
    auto animate_opacity(UiId id, Scalar to, AnimationOptions options = {}) -> Result<AnimationId, AnimationError>;
    auto animate_width(UiId id, Scalar to, AnimationOptions options = {}) -> Result<AnimationId, AnimationError>;
    auto animate_height(UiId id, Scalar to, AnimationOptions options = {}) -> Result<AnimationId, AnimationError>;
    auto animate_background(UiId id, Color to, AnimationOptions options = {}) -> Result<AnimationId, AnimationError>;
    auto animation_state(AnimationId id) const -> Result<AnimationState, AnimationError>;
    auto retarget_animation(AnimationId id, AnimationValue to, AnimationOptions options)
        -> Result<empty, AnimationError>;
    auto retarget_animation(AnimationId id, AnimationValue to) -> Result<empty, AnimationError>;
    auto cancel_animation(AnimationId id) -> Result<empty, AnimationError>;
    template <class F>
    auto on_animation_end(AnimationId id, F callback) -> Result<empty, AnimationError> {
        if ((layout_active_ || painting_ || evaluating_ || editing_))
            return Err(AnimationError::Reentrant);
        auto index = animation_index(id);
        if (index.is_none())
            return Err(AnimationError::InvalidHandle);
        auto item = Box<AnimationFunction<F>>::make(rstd::move(callback));
        animations_[*index].callback =
            Some(Box<AnimationCallback>::from_raw(rstd::move(item).into_raw().template cast<AnimationCallback>()));
        return Ok(empty {});
    }
    template <class F>
    auto on_animation_end(AnimationId id, BindingGuard guard, F callback) -> Result<empty, AnimationError> {
        return on_animation_end(
            id,
            [guard, callback = rstd::move(callback)](UiDocument &document, const AnimationEvent &event) mutable {
                if (!guard.alive())
                    return;
                if (event.reason == AnimationEndReason::Finished) {
                    auto mount = document.mount_state(event.target);
                    if (mount.is_err() || mount.unwrap().generation != event.mount_generation)
                        return;
                }
                callback(document, event);
            });
    }
    template <class T, class F>
    auto on_animation_end(AnimationId id, BindingGuard guard, rstd::rc::Weak<T> receiver, F callback)
        -> Result<empty, AnimationError> {
        return on_animation_end(id, [guard, receiver = rstd::move(receiver), callback = rstd::move(callback)](UiDocument &document, const AnimationEvent &event) mutable {
            auto value = receiver.upgrade();
            if (!guard.alive() || value.is_none())
                return;
            if (event.reason == AnimationEndReason::Finished) {
                auto mount = document.mount_state(event.target);
                if (mount.is_err() || mount.unwrap().generation != event.mount_generation)
                    return;
            }
            callback(*value->get(), document, event);
        });
    }
    auto animations_active() const -> bool { return !animations_.is_empty(); }
    auto animation_sample_time() const -> Option<Serial> { return animation_time_; }
    auto pending_animation_callbacks() const -> bool { return !animation_completions_.is_empty(); }
    auto poll_animation_events() -> Vec<AnimationEvent>;
    auto sample_animations(Serial time) -> Result<empty, AnimationError>;
    auto dispatch_animation_callbacks() -> Result<empty, AnimationError>;
    auto close_animations() -> Result<empty, AnimationError>;
    auto set_scene_source(UiId id, Option<ContentSource> source) -> Result<empty, UiError>;
    auto set_scene_presentation(UiId id, ImageFit fit, ImageSampling sampling,
                                Color placeholder = { 0.15, 0.15, 0.15, 1 }) -> Result<empty, UiError>;
    auto scene_placement(UiId id) -> Result<Option<ScenePlacement>, UiError>;
    auto set_image(UiId id, Option<ImageData> data) -> Result<empty, UiError>;
    auto set_resident_image(UiId id, Option<ImageResidentRequest> request) -> Result<empty, UiError>;
    auto set_image_tint(UiId id, Color tint) -> Result<empty, UiError>;
    auto set_image_radial_fill(UiId id, ImageRadialFill radial) -> Result<empty, UiError>;
    auto set_image_fit(UiId id, ImageFit fit) -> Result<empty, UiError>;
    auto set_image_sampling(UiId id, ImageSampling sampling) -> Result<empty, UiError>;
    auto image_placement(UiId id) -> Result<Option<ImagePlacement>, UiError>;
    auto set_text_service(Box<TextService> service) -> Result<empty, UiError>;
    auto text_fonts_changed() -> Result<empty, UiError>;
    auto default_text_line_size() -> Option<Size>;
    auto shape_text(TextRequest request) -> Result<TextLayout, UiError>;
    auto set_text(UiId id, ref<str> value) -> Result<empty, UiError>;
    auto set_text(UiId id, const TextBoundaries &value) -> Result<empty, UiError>;
    auto set_text_format(UiId id, TextFormat format) -> Result<empty, UiError>;

    auto set_text_font_spans(UiId id, TextFontSpans spans) -> Result<empty, UiError>;
    auto set_text_font_spans(UiId id, slice<TextFontSpan> spans) -> Result<empty, UiError>;
    auto set_text_effects(UiId id, TextEffects effects) -> Result<empty, UiError>;
    auto set_text_character_spacing(UiId id, Scalar value) -> Result<empty, UiError>;
    auto set_text_color(UiId id, Color color) -> Result<empty, UiError>;
    auto set_text_colors(UiId id, TextColors colors) -> Result<empty, UiError>;
    auto set_text_colors(UiId id, slice<TextColorSpan> spans) -> Result<empty, UiError>;
    auto set_text_decorations(UiId id, TextDecorations decorations) -> Result<empty, UiError>;
    auto set_text_decorations(UiId id, slice<TextDecorationSpan> spans) -> Result<empty, UiError>;
    auto set_text_inline_images(UiId id, TextInlineImages images) -> Result<empty, UiError>;
    auto text_links_revision(UiId id) const -> Result<Serial, UiError>;
    auto text_layout(UiId id) -> Result<TextLayout, UiError>;
    auto text_placement(UiId id) -> Result<TextPlacement, UiError>;
    auto text_error(UiId id) -> Result<Option<TextError>, UiError>;
    template <class T>
        requires(rstd::Impled<T, LayoutModifier> || rstd::Impled<T, DrawModifier>)
    auto bind_modifier(UiId id, rstd::rc::Weak<T> receiver, NodeStateKey role) -> Result<Binding, UiError> {
        return bind_modifier_receiver(id, receiver, role, bindings_.make(receiver), false);
    }
    template <class T>
        requires(rstd::Impled<T, LayoutModifier> || rstd::Impled<T, DrawModifier>)
    auto bind_modifier(UiId id, BindingReceiver<T> &receiver, NodeStateKey role) -> Result<Binding, UiError> {
        return bind_modifier_receiver(id, receiver.downgrade(), role, bindings_.make(receiver), false);
    }
    template <class T>
    auto bind_positioned_modifier(UiId id, BindingReceiver<T> &receiver, NodeStateKey role, bool observe_layout = false)
        -> Result<Binding, UiError> {
        return bind_modifier_receiver(id, receiver.downgrade(), role, bindings_.make(receiver), true, observe_layout);
    }
    template <class T>
    auto bind_observed_modifier(UiId id, BindingReceiver<T> &receiver, NodeStateKey role) -> Result<Binding, UiError> {
        return bind_modifier_receiver(id, receiver.downgrade(), role, bindings_.make(receiver), false, true);
    }

  private:
    template <class T>
    auto bind_modifier_receiver(UiId id, rstd::rc::Weak<T> receiver, NodeStateKey role, Binding binding, bool input_position,
                                bool observe_layout = false)
        -> Result<Binding, UiError> {
        struct Adapter final : ModifierReceiver {
            rstd::rc::Weak<T> receiver;
            explicit Adapter(rstd::rc::Weak<T> value) : receiver(rstd::move(value)) {}
            auto diagnostic_type() const -> const char * override { return __PRETTY_FUNCTION__; }
            auto layout() const -> bool override { return rstd::Impled<T, LayoutModifier>; }
            auto drawing() const -> bool override { return rstd::Impled<T, DrawModifier>; }
            auto measure(ModifierMeasureContext &context, LayoutConstraints constraints)
                -> Result<Size, UiError> override {
                if constexpr (rstd::Impled<T, LayoutModifier>) {
                    auto value = receiver.upgrade();
                    if (value.is_none())
                        return Err(UiError::Cancelled);
                    return rstd::as<LayoutModifier>(*value->get()).measure(context, constraints);
                } else
                    return Err(UiError::InvalidValue);
            }
            auto arrange(ModifierArrangeContext &context, Size size) -> Result<empty, UiError> override {
                if constexpr (rstd::Impled<T, LayoutModifier>) {
                    auto value = receiver.upgrade();
                    if (value.is_none())
                        return Err(UiError::Cancelled);
                    return rstd::as<LayoutModifier>(*value->get()).arrange(context, size);
                } else
                    return Err(UiError::InvalidValue);
            }
            auto draw(ModifierDrawContext &context) -> Result<empty, UiError> override {
                if constexpr (rstd::Impled<T, DrawModifier>) {
                    auto value = receiver.upgrade();
                    if (value.is_none())
                        return Err(UiError::Cancelled);
                    return rstd::as<DrawModifier>(*value->get()).draw(context);
                } else
                    return Err(UiError::InvalidValue);
            }
        };
        auto adapter = Box<Adapter>::make(rstd::move(receiver));
        auto installed = register_modifier(
            id,
            role,
            binding.guard(),
            Box<ModifierReceiver>::from_raw(rstd::move(adapter).into_raw().template cast<ModifierReceiver>()),
            input_position,
            observe_layout);
        if (installed.is_err())
            return Err(installed.unwrap_err());
        return Ok(rstd::move(binding));
    }

  public:
    auto set_modifier_order(UiId, Vec<NodeStateKey>) -> Result<empty, UiError>;
    auto invalidate_modifier(UiId, NodeStateKey, bool requested_placement = false) -> Result<empty, UiError>;
    auto set_modifier_graphics_layer(UiId, NodeStateKey, GraphicsLayerProperties) -> Result<empty, UiError>;
    auto modifier_geometry(UiId, NodeStateKey) -> Result<ModifierGeometry, UiError>;
    auto content_geometry(UiId) -> Result<ModifierGeometry, UiError>;
    auto layout_slot(UiId id) const -> Result<Option<Rect>, UiError>;
    // Move an existing place_child slot in the parent's arrange coordinates, preserving its size and mapping.
    auto reposition_child(UiRelation relation, Point origin) -> Result<empty, UiError>;
    template <class F>
    auto bind_subcomposition(UiId id, F callback) -> Result<SubcompositionLease, UiError> {
        return bind_subcomposition_receiver(id,
                                            Box<rstd::dyn<rstd::FnMut<Result<empty, UiError>(SubcompositionRequest)>>>::make(rstd::move(callback)),
                                            false);
    }
    template <class F>
    auto bind_measurement_subcomposition(UiId id, F callback) -> Result<SubcompositionLease, UiError> {
        auto receiver = [this, callback = rstd::move(callback), id](SubcompositionRequest request) mutable
            -> Result<empty, UiError> {
            auto node = resolve(id);
            auto current = node ? node->subcomposition.upgrade() : None<Rc<DocumentSubcomposition>>();
            if (!current || !current->get()->measured || current->get()->request != Some(request))
                return Err(UiError::Cancelled);
            return callback(request, *current->get()->measured);
        };
        return bind_subcomposition_receiver(id,
                                            Box<rstd::dyn<rstd::FnMut<Result<empty, UiError>(SubcompositionRequest)>>>::make(rstd::move(receiver)),
                                            true);
    }
    auto complete_subcomposition(const SubcompositionLease &, SubcompositionRequest) -> Result<bool, UiError>;
    auto bind_layout_subcomposition(
        UiId, Box<rstd::dyn<rstd::FnMut<Result<empty, UiError>(SubcompositionRequest)>>>,
        LayoutSubcompositionMeasure) -> Result<SubcompositionLease, UiError>;
    auto dispatch_subcompositions() -> Result<usize, UiError>;
    auto pending_subcompositions() -> usize;
    auto subcomposition_requests() -> Vec<SubcompositionRequest>;
    template <class T>
        requires rstd::Impled<T, Layout>
    auto install_layout(UiId id, T strategy) -> Result<empty, UiError> {
        if (layout_active_ || painting_ || evaluating_ || editing_ || routing_)
            return Err(UiError::Routing);
        auto node = resolve(id);
        if (!node)
            return Err(UiError::InvalidId);
        node->layout_strategy = Some(detail::document_box<rstd::dyn<Layout>>(rstd::move(strategy)));
        node->layout_binding = None();
        changed(true, Some(id));
        return Ok(empty {});
    }
    auto set_layout_strategy(UiId id, Box<LayoutStrategy> strategy) -> Result<empty, UiError>;
    template <class T>
        requires rstd::Impled<T, Layout>
    auto attach_layout(UiId id, NodeStateKey role = {}) -> Result<empty, UiError> {
        if (!state<T>(id, role))
            return Err(UiError::InvalidId);
        struct Adapter {
            UiDocument *document;
            UiId id;
            NodeStateKey role;
            auto measure(LayoutMeasureContext &context, LayoutConstraints c) -> Result<Size, UiError> {
                auto receiver = document->state<T>(id, role);
                if (!receiver)
                    return Err(UiError::Cancelled);
                return rstd::as<Layout>(*receiver).measure(context, c);
            }
            auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
                auto receiver = document->state<T>(id, role);
                if (!receiver)
                    return Err(UiError::Cancelled);
                return rstd::as<Layout>(*receiver).arrange(context, size);
            }
        };
        return install_layout(id, Adapter { this, id, role });
    }
    template <class T>
        requires rstd::Impled<T, Layout>
    auto bind_layout(UiId id, rstd::rc::Weak<T> receiver) -> Result<Binding, UiError> {
        return bind_layout_receiver(id, receiver, bindings_.make(receiver));
    }
    template <class T>
        requires rstd::Impled<T, Layout>
    auto bind_layout(UiId id, BindingReceiver<T> &receiver) -> Result<Binding, UiError> {
        return bind_layout_receiver(id, receiver.downgrade(), bindings_.make(receiver));
    }

  private:
    template <class T>
    auto bind_layout_receiver(UiId id, rstd::rc::Weak<T> receiver, Binding binding) -> Result<Binding, UiError> {
        if (!binding.alive())
            return Err(UiError::Cancelled);
        struct Adapter {
            rstd::rc::Weak<T> receiver;
            BindingGuard guard;
            auto measure(LayoutMeasureContext &context, LayoutConstraints c) -> Result<Size, UiError> {
                auto value = receiver.upgrade();
                if (!guard.alive() || value.is_none())
                    return Err(UiError::Cancelled);
                return rstd::as<Layout>(*value->get()).measure(context, c);
            }
            auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
                auto value = receiver.upgrade();
                if (!guard.alive() || value.is_none())
                    return Err(UiError::Cancelled);
                return rstd::as<Layout>(*value->get()).arrange(context, size);
            }
        };
        auto result = install_layout(id, Adapter { rstd::move(receiver), binding.guard() });
        if (result.is_err())
            return Err(result.unwrap_err());
        resolve(id)->layout_binding = Some(binding.guard());
        track_binding(id, *resolve(id)->layout_binding);
        return Ok(rstd::move(binding));
    }

  public:
    template <class T>
        requires rstd::Impled<T, Paint>
    auto install_paint(UiId id, T painter) -> Result<empty, UiError> {
        if (layout_active_ || painting_ || evaluating_ || editing_ || routing_)
            return Err(UiError::Routing);
        auto node = resolve(id);
        if (!node)
            return Err(UiError::InvalidId);
        node->painter = Some(detail::document_box<rstd::dyn<Paint>>(rstd::move(painter)));
        node->paint_binding = None();
        return invalidate_paint(id);
    }
    template <class T>
        requires rstd::Impled<T, Paint>
    auto attach_paint(UiId id, NodeStateKey role = {}) -> Result<empty, UiError> {
        if (!state<T>(id, role))
            return Err(UiError::InvalidId);
        struct Adapter {
            UiDocument *document;
            UiId id;
            NodeStateKey role;
            auto paint(PaintContext &context) -> Result<empty, UiError> {
                auto receiver = document->state<T>(id, role);
                if (!receiver)
                    return Err(UiError::Cancelled);
                return rstd::as<Paint>(*receiver).paint(context);
            }
        };
        return install_paint(id, Adapter { this, id, role });
    }
    template <class T>
        requires rstd::Impled<T, Paint>
    auto bind_paint(UiId id, rstd::rc::Weak<T> receiver) -> Result<Binding, UiError> {
        return bind_paint_receiver(id, receiver, bindings_.make(receiver));
    }
    template <class T>
        requires rstd::Impled<T, Paint>
    auto bind_paint(UiId id, BindingReceiver<T> &receiver) -> Result<Binding, UiError> {
        return bind_paint_receiver(id, receiver.downgrade(), bindings_.make(receiver));
    }

  private:
    template <class T>
    auto bind_paint_receiver(UiId id, rstd::rc::Weak<T> receiver, Binding binding) -> Result<Binding, UiError> {
        if (!binding.alive())
            return Err(UiError::Cancelled);
        struct Adapter {
            rstd::rc::Weak<T> receiver;
            BindingGuard guard;
            auto paint(PaintContext &context) -> Result<empty, UiError> {
                auto value = receiver.upgrade();
                if (!guard.alive() || value.is_none())
                    return Err(UiError::Cancelled);
                return rstd::as<Paint>(*value->get()).paint(context);
            }
        };
        auto result = install_paint(id, Adapter { rstd::move(receiver), binding.guard() });
        if (result.is_err())
            return Err(result.unwrap_err());
        resolve(id)->paint_binding = Some(binding.guard());
        track_binding(id, *resolve(id)->paint_binding);
        return Ok(rstd::move(binding));
    }

  public:
    auto invalidate_layout(UiId id) -> Result<empty, UiError>;
    auto layout_diagnostics() const -> slice<LayoutDiagnostic> { return layout_diagnostics_.view(); }
    auto patch_style(UiId id, const NodeStylePatch &patch) -> Result<empty, UiError>;
    auto set_layout(UiId id, LayoutStyle value) -> Result<empty, UiError>;
    auto premeasure_detached(UiId id, LayoutConstraints constraints) -> Result<Size, UiError>;
    auto set_background(UiId id, Color value, Scalar radius = 0) -> Result<empty, UiError>;
    auto set_transform(UiId id, Transform value) -> Result<empty, UiError>;
    auto set_opacity(UiId id, Scalar value) -> Result<empty, UiError>;
    auto set_z_index(UiId id, Scalar value) -> Result<empty, UiError>;
    auto set_content_tint(UiId id, Color value) -> Result<empty, UiError>;
    auto set_paint_color(UiId id, Color value) -> Result<empty, UiError>;
    auto set_clip(UiId id, Clip value) -> Result<empty, UiError>;
    auto set_visible(UiId id, bool value) -> Result<empty, UiError>;
    auto set_hit_self(UiId id, bool value) -> Result<empty, UiError>;
    auto set_text_input_area(UiId id, Option<Rect> area) -> Result<empty, UiError>;
    auto set_text_input_action(UiId id, TextInputAction action) -> Result<empty, UiError>;
    auto set_interaction(UiId id, bool hit_test_visible, bool enabled, bool focusable) -> Result<empty, UiError>;
    auto set_viewport_axes(UiId id, ScrollAxes axes) -> Result<empty, UiError>;
    auto set_viewport_layout(UiId id, ScrollAxes axes, Option<ViewportLayoutOptions> options = {})
        -> Result<empty, UiError>;
    auto set_viewport_requires_bounds(UiId id, bool required) -> Result<empty, UiError>;
    auto set_viewport_boundary(UiId id, ViewportBoundary boundary) -> Result<empty, UiError>;
    auto set_viewport_offset(UiId id, Point offset) -> Result<empty, UiError>;
    auto viewport_metrics(UiId id) -> Result<ViewportMetrics, UiError>;
    // Callbacks observe a completed snapshot; structural changes must be deferred.
    auto on_geometry_changed(UiId source, UiId reference, auto callback) -> Result<Binding, UiError> {
        return observe_geometry(source, reference, {}, false, [callback = rstd::move(callback)](const DocumentGeometryValue &value) mutable {
            callback(Option<RelativeGeometry>(value.relative));
        });
    }
    auto on_modifier_geometry_changed(UiId source, NodeStateKey role, UiId reference, auto callback) -> Result<Binding, UiError> {
        return observe_geometry(source, reference, Some(role), false, [callback = rstd::move(callback)](const DocumentGeometryValue &value) mutable {
            callback(value.relative);
        });
    }
    auto on_modifier_layout_changed(UiId source, NodeStateKey role, auto callback) -> Result<Binding, UiError> {
        return observe_geometry(source, source, Some(role), true, [callback = rstd::move(callback)](const DocumentGeometryValue &value) mutable {
            callback(value.coordinates);
        });
    }

  private:
    auto observe_geometry(UiId source, UiId reference, Option<NodeStateKey> role, bool coordinates, auto callback)
        -> Result<Binding, UiError> {
        if (!valid(source) || !valid(reference))
            return Err(UiError::InvalidId);
        if (geometry_.observers.len() >= usize(4096) || geometry_.next == ~Serial {})
            return Err(UiError::Limit);
        auto observer = rstd::rc::make_rc_in<GeometryObserver>(detail::document_allocator(), source, reference, role, coordinates);
        auto connected = observer.get()->changed.connect(bindings_, rstd::move(callback));
        if (connected.is_err())
            return Err(UiError::Limit);
        auto binding = rstd::move(connected).unwrap();
        if (!binding.alive())
            return Ok(rstd::move(binding));
        observer.get()->subscriber = binding.guard();
        const auto key = geometry_.next++;
        geometry_.observers.insert(key, rstd::move(observer));
        geometry_.pending.insert(key, true);
        binding.guard().notify_disconnect([this, key] {
            geometry_.remove(key);
        });
        bindings_.wake();
        return Ok(rstd::move(binding));
    }

  public:
    auto pending_geometry_callbacks() const -> bool {
        return geometry_.stale || !geometry_.pending.is_empty() || pending_text_layouts_;
    }
    // Observe the mounted node's published text layout without shaping a second layout.
    auto on_text_layout_changed(UiId id, auto callback) -> Result<Binding, UiError> {
        auto node = resolve(id);
        if (!node)
            return Err(UiError::InvalidId);
        if (!node->text)
            return Err(UiError::InvalidValue);
        if (text_layout_observers_.len() >= usize(4096))
            return Err(UiError::Limit);
        auto observer = rstd::rc::make_rc_in<TextLayoutObserver>(detail::document_allocator(), id);
        auto connected = observer.get()->changed.connect(bindings_, rstd::move(callback));
        if (connected.is_err())
            return Err(UiError::Limit);
        auto binding = rstd::move(connected).unwrap();
        if (!binding.alive())
            return Ok(rstd::move(binding));
        observer.get()->subscriber = binding.guard();
        text_layout_observers_.push(rstd::move(observer));
        pending_text_layouts_ = true;
        bindings_.wake();
        return Ok(rstd::move(binding));
    }
    auto dispatch_geometry_callbacks(const UiUpdate &snapshot) -> Result<empty, UiError>;
    auto dispatch_geometry_callbacks(const InputSnapshot &snapshot) -> Result<empty, UiError> {
        return dispatch_geometry_callbacks(snapshot.update_);
    }
    // Observers receive a completed layout snapshot; structural changes must be deferred.
    auto on_viewport_changed(UiId id, auto callback) -> Result<Binding, UiError> {
        auto node = resolve(id);
        if (!node)
            return Err(UiError::InvalidId);
        if (node->viewport.is_none())
            return Err(UiError::InvalidValue);
        auto &view = **node->viewport;
        if (view.observer.is_none()) {
            view.observer = Some(rstd::rc::make_rc_in<ViewportObserver>(detail::document_allocator()));
            observed_viewports_.push(UiId(id));
        }
        auto observer = *view.observer;
        auto connected = observer.get()->changed.connect(bindings_, rstd::move(callback));
        if (connected.is_err())
            return Err(UiError::Limit);
        auto binding = rstd::move(connected).unwrap();
        observer.get()->subscribers.push(binding.guard());
        observer.get()->published = None();
        pending_viewports_ = true;
        bindings_.wake();
        return Ok(rstd::move(binding));
    }
    auto pending_viewport_callbacks() const -> bool { return pending_viewports_; }
    // Layout may request a new snapshot observation without changing the viewport geometry.
    auto invalidate_viewport_observation(UiId id) -> Result<empty, UiError> {
        auto node = resolve(id);
        if (!node)
            return Err(UiError::InvalidId);
        if (!node->viewport)
            return Err(UiError::InvalidValue);
        auto &view = **node->viewport;
        if (view.observer) {
            view.observer->get()->published = None();
            pending_viewports_ = true;
        }
        return Ok(empty {});
    }
    template <class Snapshot>
    auto dispatch_viewport_callbacks(const Snapshot &snapshot) -> Result<empty, UiError> {
        auto scope = acquire_route();
        if (scope.is_err())
            return Err(scope.unwrap_err());
        if (snapshot.document() != session_)
            return Err(UiError::InvalidValue);
        pending_viewports_ = false;
        auto observed = Vec<UiId>::from(observed_viewports_.as_slice());
        for (auto id : observed) {
            auto node = resolve(id);
            if (!node || node->viewport.is_none() || (*node->viewport)->observer.is_none())
                continue;
            auto observer = *(*node->viewport)->observer;
            observer.get()->subscribers.retain([](const auto &guard) {
                return guard.alive();
            });
            if (observer->subscribers.is_empty()) {
                observer.get()->changed.close();
                (*node->viewport)->observer = None();
                continue;
            }
            auto visual = snapshot.get(id);
            if (!visual || visual->viewport.is_none()) {
                observer.get()->published = None();
                continue;
            }
            auto metrics = *visual->viewport;
            if (observer->published == Some(metrics) && observer->mount == visual->mount_generation)
                continue;
            observer.get()->published = Some(metrics);
            observer.get()->mount = visual->mount_generation;
            auto emitted = observer.get()->changed.emit(metrics);
            if (emitted.is_err())
                return Err(UiError::Routing);
        }
        observed_viewports_.retain([this](UiId id) {
            auto node = resolve(id);
            return node && node->viewport.is_some() && (*node->viewport)->observer.is_some();
        });
        return Ok(empty {});
    }
    auto viewport_content(UiId id) -> Result<Option<UiId>, UiError>;
    template <class Snapshot>
    auto bring_into_view(const Snapshot &update, UiId target, Option<Rect> region = {})
        -> Result<BringIntoViewResult, UiError> {
        if (!can_route())
            return Err(UiError::Routing);
        if (update.document() != session_ || !valid(target))
            return Err(UiError::InvalidId);
        if (layout_dirty_ || !frame_current(update.revision()))
            return Err(UiError::LayoutPending);
        auto item = update.get(target);
        if (!item || !mounted(target))
            return Err(UiError::InvalidId);
        auto rect = region.is_some() ? *region : item->layout_bounds;
        if (!rect.valid())
            return Err(UiError::InvalidValue);
        DocumentRevealRegion visible(rect);
        Vec<UiId> path;
        auto cursor = Some(target);
        while (cursor.is_some()) {
            if (path.len() >= slots_.len())
                return Err(UiError::Cycle);
            auto node = update.get(*cursor);
            if (!node)
                return Err(UiError::InvalidId);
            path.push(UiId(*cursor));
            cursor = node->parent;
        }
        if (path.is_empty() || Some(path[path.len() - usize(1)]) != root_)
            return Err(UiError::InvalidId);
        for (auto id : path) {
            const auto &node = *update.get(id);
            if (!node.properties.visible)
                return Ok(BringIntoViewResult { RevealStatus::Hidden });
            if (visual_to_parent(update, node).inverse().is_none())
                return Ok(BringIntoViewResult { RevealStatus::NonInvertible });
            if (node.viewport.is_some() && (node.viewport->viewport.width == 0 || node.viewport->viewport.height == 0))
                return Ok(BringIntoViewResult { RevealStatus::Partial });
        }
        struct OffsetChange {
            UiId id;
            Point offset;
        };
        Vec<OffsetChange> changes;
        BringIntoViewResult result;
        auto nearest = [](Scalar start, Scalar size, Scalar low, Scalar extent) -> Scalar {
            auto end = start + size, high = low + extent;
            if (start < low && end > high)
                return 0;
            if (start < low)
                return size <= extent ? start - low : end - high;
            if (end > high)
                return size <= extent ? end - high : start - low;
            return 0;
        };
        for (auto id : path) {
            const auto &node = *update.get(id);
            const auto &clip = node.properties.clip;
            if (node.viewport.is_some() && id != target) {
                auto inverse = node.properties.clip_transform.inverse();
                if (inverse.is_none())
                    return Ok(BringIntoViewResult { RevealStatus::NonInvertible });
                auto mapped = visible.map(*inverse);
                if (mapped.is_err())
                    return Err(mapped.unwrap_err());
                auto bounds = visible.bounds();
                if (bounds.is_err())
                    return Err(bounds.unwrap_err());
                rect = bounds.unwrap();
                const auto &metrics = *node.viewport;
                const auto viewport_bounds = clip.bounds();
                Point requested {
                    metrics.offset.x + nearest(rect.x, rect.width, viewport_bounds.x, metrics.viewport.width),
                    metrics.offset.y + nearest(rect.y, rect.height, viewport_bounds.y, metrics.viewport.height)
                };
                if (!finite(requested.x) || !finite(requested.y))
                    return Err(UiError::InvalidValue);
                Point offset { limit(requested.x, metrics.maximum.x), limit(requested.y, metrics.maximum.y) };
                auto shifted = visible.map({ 1, 0, 0, 1, metrics.offset.x - offset.x, metrics.offset.y - offset.y });
                if (shifted.is_err())
                    return Err(shifted.unwrap_err());
                mapped = visible.map(node.properties.clip_transform);
                if (mapped.is_err())
                    return Err(mapped.unwrap_err());
                if (offset != metrics.offset)
                    changes.push(OffsetChange { id, offset });
            }
            Clip clips[] { node.properties.clip, node.properties.layout_clip };
            Transform coordinates[] { node.properties.clip_transform, node.properties.layout_clip_transform };
            for (unsigned index = 0; index < 2; ++index) {
                if (!clips[index].enabled)
                    continue;
                auto inverse = coordinates[index].inverse();
                if (inverse.is_none())
                    return Ok(BringIntoViewResult { RevealStatus::NonInvertible });
                auto mapped = visible.map(*inverse);
                if (mapped.is_err())
                    return Err(mapped.unwrap_err());
                auto clipped = visible.clip(clips[index].bounds());
                if (clipped.is_err())
                    return Err(clipped.unwrap_err());
                if (clipped.unwrap())
                    result.status = RevealStatus::Partial;
                mapped = visible.map(coordinates[index]);
                if (mapped.is_err())
                    return Err(mapped.unwrap_err());
            }
            if (visible.points.is_empty()) {
                result.status = RevealStatus::Partial;
                break;
            }
            if (node.parent.is_some()) {
                auto mapped = visible.map(visual_to_parent(update, node));
                if (mapped.is_err())
                    return Err(mapped.unwrap_err());
            }
            auto bounds = visible.bounds();
            if (bounds.is_err())
                return Err(bounds.unwrap_err());
            rect = bounds.unwrap();
        }
        for (const auto &change : changes) {
            auto &view = **resolve(change.id)->viewport;
            view.requested = change.offset;
            view.metrics.offset = change.offset;
            ++result.scrolled_viewports;
            changed(false, Some(UiId(change.id)));
        }
        return Ok(result);
    }

  private:
    auto update_impl(Size viewport, bool recording, detail::DocumentVector<UiId> &inverse_changes, Option<FullCollectReason> &full_reason)
        -> Result<UiUpdate::Data, UiError>;

  public:
    auto input_stats() const -> UpdateStats { return input_stats_; }
    auto update_stats() const -> UpdateStats { return stats_; }
    auto input_snapshot(Size viewport, DiagnosticsOptions options = {}) -> Result<InputSnapshot, UiError>;
    auto last_update_timings() const -> Option<UpdateTimings> { return last_timings_; }
    auto update(Size viewport, DiagnosticsOptions options = {}, bool recording = true) -> Result<UiUpdate, UiError>;
};
} // namespace vui
