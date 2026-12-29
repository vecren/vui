export module vui.compose:runtime;
import :inputs;
import :element;
import :environment;
import :modifier.element;
import :modifier.node;
import :saveable;
import :types;
import vui;
export import :statistics;
using namespace rstd::prelude;
using vui::compose::detail::make_composition_rc;
using vui::compose::detail::composition_allocator;
using vui::compose::detail::CompositionBox;
using vui::compose::detail::CompositionMap;
using namespace rstd::literals;
using rstd::rc::Rc;

namespace vui::compose::detail {
struct SubcomposeSlotsAccess;
}

export namespace vui::compose {
enum class MemoryKind { Remember,
                        Change,
                        State,
                        SavedState,
                        Node };
struct MemorySlot {
    Key key;
    MemoryKind kind;
    EffectKeys dependencies;
    Rc<MemoryPayload> payload;
    bool alive { true }, committed {};
    MemorySlot(Key name, MemoryKind value, Rc<MemoryPayload> data, EffectKeys keys = {})
        : key(rstd::move(name)), kind(value), dependencies(rstd::move(keys)), payload(rstd::move(data)) {}
};
template <class T>
class Remembered {
    rstd::rc::Weak<MemorySlot> slot_;

  public:
    explicit Remembered(rstd::rc::Weak<MemorySlot> slot) : slot_(rstd::move(slot)) {}
    auto get() const -> ComposeResult<T *> {
        auto slot = slot_.upgrade();
        if (slot.is_none() || !slot->get()->alive)
            return Err(ComposeError(ComposeStage::Closed));
        return Ok<T *, ComposeError>(&slot->get()->payload.get()->get<T>());
    }
};
template <class T>
class State {
    rstd::rc::Weak<MemorySlot> slot_;
    vui::state::Value<T> value_;
    auto cell() const -> ComposeResult<Rc<MemorySlot>> {
        auto slot = slot_.upgrade();
        if (slot.is_none() || !slot->get()->alive || !slot->get()->committed)
            return Err(ComposeError(ComposeStage::Closed));
        return Ok<Rc<MemorySlot>, ComposeError>(rstd::move(*slot));
    }

  public:
    State(rstd::rc::Weak<MemorySlot> slot, vui::state::Value<T> value) : slot_(rstd::move(slot)), value_(value) {}
    auto value() const -> vui::state::Value<T> { return value_; }
    [[clang::annotate("vui.compose.hook.v2")]]
    auto get(CallSite site = {}) const -> typename InputTraits<T>::Stored;
    auto committed() const -> ComposeResult<vui::state::ValueSnapshot<T>> {
        auto opened = cell();
        if (opened.is_err())
            return Err(opened.unwrap_err());
        auto snapshot = vui::state::read(value_);
        if (snapshot.is_err())
            return Err(state_error(snapshot.unwrap_err()));
        return Ok<vui::state::ValueSnapshot<T>, ComposeError>(snapshot.unwrap());
    }
    auto set(T value) const -> ComposeResult<empty> {
        auto opened = cell();
        if (opened.is_err())
            return Err(opened.unwrap_err());
        auto slot = opened.unwrap();
        auto &cell = slot.get()->payload.get()->template get<vui::state::Cell<T>>();
        auto result = cell.set(rstd::move(value));
        return result.is_ok() ? ComposeResult<empty>(Ok(empty {}))
                              : ComposeResult<empty>(Err(state_error(result.unwrap_err())));
    }
    template <class F>
    auto update(F change) const -> ComposeResult<empty> {
        auto opened = cell();
        if (opened.is_err())
            return Err(opened.unwrap_err());
        auto slot = opened.unwrap();
        auto &source = slot.get()->payload.get()->template get<vui::state::Cell<T>>();
        auto started = vui::state::begin_update(value_.graph());
        if (started.is_err())
            return Err(state_error(started.unwrap_err()));
        auto batch = started.unwrap();
        auto read = batch.read(source);
        if (read.is_err())
            return Err(state_error(read.unwrap_err()));
        auto written = batch.set(source, change(read.unwrap().value()));
        if (written.is_err())
            return Err(state_error(written.unwrap_err()));
        auto committed = batch.commit();
        return committed.is_ok() ? ComposeResult<empty>(Ok(empty {}))
                                 : ComposeResult<empty>(Err(state_error(committed.unwrap_err())));
    }
};
struct EffectFunction {
    rstd::source_location source;
    CompositionBox<rstd::dyn<rstd::FnMut<ComposeResult<EffectLease>(CommittedContext &)>>> invoke;
    template <class F>
    explicit EffectFunction(F start, rstd::source_location location = {})
        : source(location),
          invoke(decltype(invoke)::make_in(composition_allocator(), rstd::move(start))) {
    }
};
struct EffectSlot {
    Key key;
    EffectKeys keys;
    Rc<EffectFunction> start;
    Option<EffectLease> lease;
    bool attempted {};
    EffectSlot(Key name, EffectKeys values, Rc<EffectFunction> callback)
        : key(rstd::move(name)), keys(rstd::move(values)), start(rstd::move(callback)) {}
};
struct DependencyWatch {
    vui::state::NodeId id;
    vui::state::Subscription subscription;
    Serial invalidated {};
    explicit DependencyWatch(vui::state::NodeId value) : id(value) {}
};
struct DependencyRead {
    Rc<vui::state::StoreObservationLease> lease;
    Rc<DependencyWatch> watch;
    // Zero preserves snapshot identity and epoch observations.
    vui::state::Version version {};
};
class ComposeBuild;
struct SavedPathFrame {
    const SavedPathFrame *parent;
    const ElementData *element;
    usize position;
};
struct SavedScopeCursor {
    const ElementData *item {};
    const SavedItemValues *restore {};
    const SavedPathFrame *path {};
    bool read_only {};
    auto address(Key key) const -> SavedAddress;
};
struct SavedStateSlot {
    SavedAddress address;
    const MemorySlot *slot;
    ComposeResult<Rc<MemoryPayload>> (*capture)(ComposeBuild &, const MemorySlot &);
};
using CommitAction = Box<rstd::dyn<rstd::FnMut<ComposeResult<empty>(CommittedContext &)>>>;
struct ScopeState;
struct ComposeInstance;
struct ScopeCall {
    CallIdentity identity;
    rstd::any::TypeId type;
    rstd::rc::Weak<ScopeState> scope;
};
enum class ScopeInvalidation { Observed,
                               Computed,
                               Explicit,
                               Content,
                               Count };
}

namespace vui::compose {
class ObserverCall {
    friend class ComposeBuild;
    friend class CompositionContext;
    Rc<ElementData> record_;

  public:
    ObserverCall(CallIdentity, rstd::any::TypeId, rstd::source_location, Rc<ComponentParameters>, Rc<ViewFunction>);
};
}

export namespace vui::compose {
struct ScopeState {
    Serial invalidation {}, consumed {};
    mutable Serial trace_anchor {};
    Serial causes[unsigned(ScopeInvalidation::Count)] {};
    bool dirty { true }, alive { true }, precomposed {};
    MemoryVector<Rc<MemorySlot>> memories { composition_allocator() };
    MemoryVector<SavedStateSlot> saved_slots { composition_allocator() };
    MemoryVector<Rc<EffectSlot>> effects { composition_allocator() };
    MemoryVector<DependencyRead> reads { composition_allocator() };
    MemoryVector<LocalRead> local_reads { composition_allocator() };
    MemoryVector<ScopeCall> calls { composition_allocator() };
    MemoryVector<ObserverCall> observers { composition_allocator() };
    rstd::rc::Weak<ComposeInstance> instance;
    Rc<ViewFunction> restart;
    MemoryVector<Rc<CommitAction>> deferred_actions { composition_allocator() };
    auto can_validate() const -> bool;
    void settle(Serial through);
};
struct ScopeDraft {
    Rc<ScopeState> scope;
    MemoryVector<Rc<MemorySlot>> memories { composition_allocator() };
    MemoryVector<SavedStateSlot> saved_slots { composition_allocator() };
    MemoryVector<Rc<EffectSlot>> effects { composition_allocator() };
    MemoryVector<DependencyRead> reads { composition_allocator() };
    MemoryVector<LocalRead> local_reads { composition_allocator() };
    MemoryVector<ScopeCall> calls { composition_allocator() };
    MemoryVector<ObserverCall> observers { composition_allocator() };
    Rc<ViewFunction> restart;
    Vec<CommitAction> actions;
    MemoryVector<Rc<CommitAction>> deferred_actions { composition_allocator() };
    Serial invalidation;
    bool precompose {};
    explicit ScopeDraft(Rc<ScopeState> value);
    template <class T, class F>
    auto memory(MemoryKind kind, Key key, F make, EffectKeys dependencies = {}) -> ComposeResult<Rc<MemorySlot>> {
        auto reusable = reuse_memory(kind, key, rstd::any::TypeId::of<T>(), dependencies);
        if (reusable.is_err())
            return Err(reusable.unwrap_err());
        if (auto slot = rstd::move(reusable).unwrap())
            return Ok<Rc<MemorySlot>, ComposeError>(rstd::move(slot).unwrap());
        auto made = make();
        if (made.is_err())
            return Err(made.unwrap_err());
        auto payload = make_composition_rc<MemoryPayload>(rstd::move(made.unwrap()));
        return Ok<Rc<MemorySlot>, ComposeError>(add_memory(kind, rstd::move(key), rstd::move(payload), rstd::move(dependencies)));
    }

  private:
    auto reuse_memory(MemoryKind kind, const Key &key, rstd::any::TypeId type, const EffectKeys &dependencies)
        -> ComposeResult<Option<Rc<MemorySlot>>>;
    auto add_memory(MemoryKind kind, Key key, Rc<MemoryPayload> value, EffectKeys dependencies)
        -> Rc<MemorySlot>;
};
struct EvaluatedCall {
    Option<CompositionBox<ScopeDraft>> scope;
    Rc<ScopeState> skipped;
    Serial validated {};
    const ScopeState *adopted {};
    bool placed {};
};
struct NativePayload {
    virtual ~NativePayload() = default;
    virtual auto type() const -> rstd::any::TypeId = 0;
};
template <class T>
struct NativeValue final : NativePayload {
    Rc<T> value;
    explicit NativeValue(Rc<T> source) : value(rstd::move(source)) {}
    auto type() const -> rstd::any::TypeId override { return rstd::any::TypeId::of<T>(); }
};
struct AttachedBehaviorSlot {
    rstd::any::TypeId type;
    NodeStateKey role { rstd::any::TypeId::of<AttachedBehaviorSlot>(), new_session() };
    Rc<AttachedModifierNode> node;
    Rc<ErasedModifierNodeElement> applied;
    Vec<Rc<AttachedBehaviorSlot>> delegates;
    Vec<ModifierLocalSource> locals;
    Option<Binding> input;
    Option<Binding> modifier;
    Option<EffectLease> lease;
    bool attempted {}, input_group {};
    AttachedBehaviorSlot(rstd::any::TypeId element_type, Rc<AttachedModifierNode> value)
        : type(element_type), node(rstd::move(value)) {}
    void close() {
        for (usize i = delegates.len(); i > usize(); --i)
            delegates[i - usize(1)].get()->close();
        delegates.clear();
        if (input.is_some())
            input->disconnect();
        if (modifier.is_some())
            modifier->disconnect();
        lease = None();
        locals.clear();
    }
};
struct AttachedBehaviorDraft {
    Rc<AttachedBehaviorSlot> slot;
    Rc<ErasedModifierNodeElement> element;
    Option<usize> owner;
};
struct DetachedChildStore {
    CompositionEnvironment environment;
    MemoryVector<Rc<ComposeInstance>> slots { composition_allocator() };
};
using SubcomposeIndex = CompositionMap<Serial, usize>;
struct SubcomposeSlot {
    Serial id;
    Option<Element> declaration; // Absent when the caller keeps the committed declaration.
    bool recycle {};
    LazySlotOrigin origin {};
    LazySlotCause replacement {};
};
struct ComposeInstance {
    Serial anchor { new_session() }, parent {};
    usize position {};
    Element element;
    Option<Element> output;
    Option<UiId> id;
    Rc<ScopeState> scope;
    Rc<SavedItemActivation> saved_activation;
    Rc<SavedItemValues> saved_preview;
    MemoryVector<Rc<NativePayload>> native { composition_allocator() };
    MemoryVector<Rc<ComposeInstance>> children { composition_allocator() };
    Option<CompositionBox<SubcomposeIndex>> subcompose_index;
    Option<CompositionEnvironment> layout_subcompose_environment;
    Option<CompositionBox<DetachedChildStore>> detached_children;
    Serial detached_parent {};
    MemoryVector<Rc<EffectSlot>> mounts { composition_allocator() };
    Vec<Rc<AttachedBehaviorSlot>> attached;
    Vec<UiId> roots;
    Vec<UiId> overlays;
    Option<LocalRead> layout_locale;
    bool rtl {};
    MemoryVector<LocalRead> inherited_reads { composition_allocator() };
    Vec<usize> movable_children;
    bool owns_children {};
    bool detached {}, native_active {}, saveable_read_only {};
    Rc<NodeLink> link { make_composition_rc<NodeLink>() };
    auto has_movable() const -> bool {
        return element_data(element).kind == ElementKind::Movable || !movable_children.is_empty();
    }
};
struct ComposeRoot {
    Option<UiNodeRef> prepared;
    Option<UiId> existing;
};
class SlotTable {
    friend class ComposeBuild;
    friend class CompositionRuntime;
    struct SubcomposeRequest {
        Vec<SubcomposeSlot> slots;
        CommitAction committed;
#if LITO_FEAT_COMPOSE_STATISTICS
        LazyWindowCause cause {};
#endif
    };
    CompositionMap<Serial, ComposeInstance *> groups_;
    CompositionMap<Serial, Serial> invalidations_;
    CompositionMap<Serial, Rc<SubcomposeRequest>> subcompositions_;
    CompositionMap<Serial, rstd::rc::Weak<ComposeInstance>> movable_;
    CompositionMap<Serial, const ComposeInstance *> references_;
    CompositionMap<Serial, const ComposeInstance *> detached_;
    Serial sequence_ {};

  public:
    SlotTable();
    Rc<ComposeInstance> root;
    Serial validated_revision {};
    static auto reference_key(const NodeLink *link) -> Serial {
        return Serial(reinterpret_cast<rstd::uintptr_t>(link));
    }
    auto group(Serial anchor) const -> const ComposeInstance *;
    auto node_source(UiId node) const -> Option<NodeSource>;
    auto mutable_group(Serial anchor) -> ComposeInstance *;
    auto invalidations() const { return invalidations_.iter(); }
    auto stamp(Serial anchor) const -> Serial;
    void invalidate(ScopeState &scope, ScopeInvalidation cause);
    void invalidate(const ComposeInstance &group);
    void settle(Serial anchor, Serial stamp);
    void place(Rc<ComposeInstance> &group, Serial parent, usize position);
    void release_reference(const ComposeInstance &group);
    void remove(const Rc<ComposeInstance> &group, const ComposeBuild *build = nullptr);
    auto movable(Serial identity) const -> Rc<ComposeInstance>;
    auto reference(Serial key) const -> const ComposeInstance *;
    auto validate_detached(UiDocument &document) const -> bool;
    void refresh_parents(Serial anchor);
    void clear();
};
struct MovableClaim {
    Rc<MovableIdentity> identity;
    Rc<ComposeInstance> instance;
    Vec<ComposeRoot> before, after;
    bool relocating {};
};
struct ComposeDraft {
    Element element;
    Option<Element> output;
    Rc<ComposeInstance> instance;
    Option<CompositionBox<ScopeDraft>> scope;
    Rc<ScopeState> transferred_scope;
    Rc<SavedItemValues> saved_preview;
    Rc<SavedItemActivation> new_saved_activation;
    MemoryVector<Rc<NativePayload>> native { composition_allocator() };
    MemoryVector<Rc<ComposeDraft>> children { composition_allocator() };
    MemoryVector<Rc<ComposeInstance>> committed_children { composition_allocator() };
    Option<Vec<SubcomposeSlot>> slot_seeds;
    Option<CompositionBox<SubcomposeIndex>> subcompose_index;
    Vec<ComposeRoot> roots;
    Vec<UiId> resolved_roots;
    Vec<ComposeRoot> overlays;
    Vec<UiId> resolved_overlays;
    Option<UiNodeRef> node;
    Option<UiId> resolved;
    MemoryVector<Rc<EffectSlot>> mounts { composition_allocator() };
    MemoryVector<AttachedBehaviorDraft> attached { composition_allocator() };
    usize position {};
    Serial invalidation {}, validated {};
    CompositionEnvironment precompose_environment;
    Option<CompositionEnvironment> detached_environment;
    Option<CompositionEnvironment> layout_subcompose_environment;
    CompositionEnvironment modifier_environment;
    Option<LocalRead> layout_locale;
    bool rtl {};
    bool fresh {}, reused {}, sparse {}, replaces_children {}, roots_unchanged {}, overlays_unchanged {}, owns_children {},
        subcompose_slots {}, promoted {}, precompose_failed {}, precompose_reserved {}, saveable_read_only {};
};
class CompositionRuntime;

class SubcomposeSlots {
    rstd::rc::Weak<CompositionRuntime> runtime_;
    rstd::rc::Weak<ComposeInstance> parent_;
    friend class PrepareContext;
    friend class ComposeBuild;
    friend class CompositionRuntime;
    static auto identity(const Element &) -> Option<Serial>;

  public:
    auto trace_enabled() const -> bool;
    auto statistics_enabled() const -> bool;
    auto submit(Vec<SubcomposeSlot>, CommitAction committed, LazyWindowCause cause = LazyWindowCause::Normal) const
        -> ComposeResult<empty>;
    auto measure(UiSession &, SubcompositionRequest, Element, CommitAction) const
        -> Result<Option<LayoutSubcompositionDraft>, UiError>;
};

class DetachedChildren {
    rstd::rc::Weak<CompositionRuntime> runtime_;
    rstd::rc::Weak<ComposeInstance> parent_;
    friend class PrepareContext;

  public:
    auto prepare(UiSession &session, Element child) const -> bool;
    void cancel(UiSession &session, const Key &key) const;
};

class ComposeBuild {
    struct ItemScope {
        LayoutKind parent { LayoutKind::Item };
        const LayoutItem *item {};
        bool changed {}, grid {};
    };
    ItemScope item_scope_;
    struct Observation {
        vui::state::GraphView graph;
        vui::state::ObservationBatch batch;
    };
    struct ItemSave {
        Rc<SaveableStateHolder> holder;
        Rc<SavedItemActivation> activation;
        Rc<SavedItemValues> values;
    };
    struct InvalidationRoute {
        Vec<usize> children;
        Rc<SlotTable::SubcomposeRequest> subcomposition;
    };
    Vec<ItemSave> saved_items_;
    rstd::collections::HashMap<Serial, InvalidationRoute> routes_;
    struct LayoutDraft {
        Rc<ComposeDraft> tree;
        SubcompositionRequest request;
        Option<Size> desired;
    };
    rstd::collections::HashMap<Serial, LayoutDraft> layout_drafts_;
    rstd::collections::HashMap<Serial, empty> retired_anchors_;
    RecomposeTrace trace_;
    usize trace_capacity_ {}, lazy_trace_capacity_ {};
    Serial trace_generation_ {};
#if LITO_FEAT_COMPOSE_STATISTICS
    Rc<detail::StatisticsState> statistics_;
    friend class CompositionContext;
#endif
    friend class CompositionRuntime;
    auto capture_item_state(const ComposeInstance &instance) -> ComposeResult<empty>;
    struct ReconcileStart {
        Rc<ComposeDraft> plan;
        SavedScopeCursor saved;
        Option<usize> movable_claim;
        bool force, complete;
    };
    auto begin_reconcile(const Element &, Rc<ComposeInstance>, bool, const CompositionEnvironment &,
                         SavedScopeCursor) -> ComposeResult<ReconcileStart>;
    auto evaluate_call(ComposeDraft &, bool &, const CompositionEnvironment &, SavedScopeCursor, Vec<Element> &)
        -> ComposeResult<empty>;
    auto prepare_output(ComposeDraft &, bool, Vec<Element> &, const CompositionEnvironment &) -> ComposeResult<empty>;
    auto prepare_bindings(ComposeDraft &, const CompositionEnvironment &, const ItemScope &) -> ComposeResult<empty>;
    auto reconcile_children(ComposeDraft &, const Vec<usize> &, CompositionEnvironment, SavedScopeCursor)
        -> ComposeResult<empty>;
    auto replace_children(ComposeDraft &, const Vec<Element> &, bool force,
                          const CompositionEnvironment &, SavedScopeCursor, Vec<ComposeRoot> &, Vec<ComposeRoot> &)
        -> ComposeResult<empty>;
    auto replace_slots(ComposeDraft &, const SlotTable::SubcomposeRequest *, bool force,
                       const CompositionEnvironment &, SavedScopeCursor, Vec<ComposeRoot> &, Vec<ComposeRoot> &)
        -> ComposeResult<empty>;
    auto stage_child(ComposeDraft &, const Element &, Rc<ComposeInstance>, usize, bool force, bool subcomposed,
                     const CompositionEnvironment &, SavedScopeCursor, Vec<ComposeRoot> &, Vec<ComposeRoot> &,
                     const SubcomposeSlot *trace_slot = nullptr)
        -> ComposeResult<empty>;
    void trace_lazy_slot(const SubcomposeSlot &, const ComposeDraft &, const ElementData &, const ComposeInstance *,
                         const CompositionEnvironment &, bool reconciled, bool shared);
    void on_subcompose_commit(Serial anchor, const Rc<SlotTable::SubcomposeRequest> &);
    auto route_children(ComposeDraft &, Vec<ComposeRoot> roots, Vec<ComposeRoot> overlays) -> ComposeResult<empty>;
    auto reconcile_modifiers(ComposeDraft &, const Vec<Rc<AttachedBehaviorSlot>> &, slice<BehaviorDeclaration>,
                             Vec<NodeStateKey> &, Option<usize> = {}) -> ComposeResult<empty>;
    void stage_modifier_retirement(const AttachedBehaviorSlot &, UiId);

  public:
    UiSession &session;
    const rstd::rc::Weak<CompositionRuntime> &runtime;
    const UiTreeOwner &tree_owner;
    vui::state::GraphView local;
    Rc<ComposeSignal> signal;
    Rc<SlotTable> slots;
    UiEditBatch edit;
    Vec<Observation> observations;
    MemoryVector<Rc<ComposeInstance>> retired { composition_allocator() };
    MemoryVector<Rc<ComposeInstance>> parked { composition_allocator() };
    MemoryVector<MovableClaim> claims { composition_allocator() };
    Vec<Rc<AttachedBehaviorSlot>> retired_behaviors;
    Vec<Box<rstd::dyn<rstd::FnMut<ComposeResult<empty>(CommittedContext &)>>>> actions;
    Vec<Box<rstd::dyn<rstd::FnMut<ComposeResult<empty>(UiDocument::PreparedEdit &)>>>> preparers;
    Vec<Box<rstd::dyn<rstd::FnMut<Result<empty, InputError>(EventRouter &, EventRouter::BehaviorEdit &,
                                                            const UiDocument::PreparedEdit &)>>>>
        behaviors;
    Serial evaluations {}, comparisons {}, skipped {};
    Serial evaluation { new_session() };
    MemoryVector<EvaluatedCall> evaluated_calls { composition_allocator() };
    usize nodes {};
    usize skipped_groups {};
    usize &precompose_budget;
    bool speculative {};
    ComposeBuild(UiSession &ui, vui::state::GraphView graph, Rc<ComposeSignal> source, const Rc<SlotTable> &table,
                 const UiTreeOwner &owner, usize &budget, const rstd::rc::Weak<CompositionRuntime> &composition);
    auto tracing() const -> bool { return trace_generation_ != 0; }
    bool layout_drafting {};
    auto acquire_read() -> Result<UiDocument::ReadScope, UiError>;
    void trace_scope(const ScopeState &, rstd::source_location, RecomposeActivity, RecomposeReason = {}, bool = false,
                     const ElementData *element = nullptr);
    void trace_retained(const ComposeInstance &, RecomposeActivity);
    auto observe(vui::state::GraphView graph) -> ComposeResult<vui::state::ObservationBatch *>;
    auto validate_reads(const ScopeState &scope) -> bool;
    void retire(Rc<ComposeInstance> instance);
    void index_invalidations();
    auto discards(const ComposeInstance &instance) const -> bool;
    auto claim_movable(Rc<MovableIdentity>, Rc<ComposeInstance>, bool relocating = false) -> ComposeResult<usize>;
    auto claim_reused(const Rc<ComposeInstance> &, bool root_claimed = false) -> ComposeResult<empty>;
    auto retains(const Rc<ComposeInstance> &) const -> bool;
    auto retains_call_scope(const ScopeState *) const -> bool;
    auto preserve_moves() -> ComposeResult<empty>;
    auto retired_roots() const -> Vec<UiId>;
    auto stage_saved_items(ComposeDraft &draft) -> ComposeResult<empty>;
    void apply_saved_items(ComposeDraft &draft);
    auto needs_visit(const ComposeInstance &instance, const CompositionEnvironment &environment) const -> bool;
    static void committed_roots(const ComposeInstance &instance, Vec<ComposeRoot> &roots);
    static void append_roots(const ComposeDraft &draft, Vec<ComposeRoot> &roots);
    static void committed_overlays(const ComposeInstance &instance, Vec<ComposeRoot> &overlays);
    static void append_overlays(const ComposeDraft &draft, Vec<ComposeRoot> &overlays);
    static auto same_roots(const ComposeInstance &before, const ComposeDraft &after) -> bool;
    static auto same_roots(const Vec<ComposeRoot> &before, const Vec<ComposeRoot> &after) -> bool;
    void children(UiNodeRef node, const Vec<ComposeRoot> &roots);
    auto reconcile(Element value, Rc<ComposeInstance> previous, bool force,
                   CompositionEnvironment environment = {}, SavedScopeCursor saved = {})
        -> ComposeResult<Rc<ComposeDraft>>;
};
class CompositionContext {
    ComposeBuild &build_;
    ScopeDraft &draft_;
    rstd::source_location source_;
    CompositionEnvironment environment_;
    SavedScopeCursor saved_;
    Vec<Key> groups_;
    struct Occurrence {
        CallIdentity identity;
        Serial next {};
    };
    Vec<Occurrence> occurrences_;
    Vec<CallIdentity> groups_seen_;
    friend struct LazySavedState;
    void add_commit_action(CommitAction action);
    auto read_local(LocalBinding fallback, rstd::any::TypeId type) -> ComposeResult<Rc<LocalValue>>;

    template <class T, class Snapshot, auto Capture, class Restore>
    auto remember_saved(Key key, Restore restore) -> ComposeResult<Remembered<T>> {
        auto address = saved_.item ? Some(saved_.address(Key(key))) : None<SavedAddress>();
        auto slot = draft_.memory<T>(
            address ? MemoryKind::SavedState : MemoryKind::Remember,
            rstd::move(key),
            [&]() -> ComposeResult<T> {
                const auto *payload = address && saved_.restore ? saved_.restore->find(*address) : nullptr;
                if (payload && payload->type() != rstd::any::TypeId::of<Snapshot>())
                    return Err(ComposeError(ComposeStage::Type));
                return restore(payload ? &payload->get<Snapshot>() : nullptr);
            });
        if (slot.is_err())
            return Err(slot.unwrap_err());
        auto owned = slot.unwrap();
        if (address && !saved_.read_only)
            draft_.saved_slots.push({ address.unwrap(), owned.get(), [](ComposeBuild &, const MemorySlot &source) -> ComposeResult<Rc<MemoryPayload>> {
                                         const auto &value = source.payload.get()->get<T>();
                                         return Ok<Rc<MemoryPayload>, ComposeError>(make_composition_rc<MemoryPayload>(Capture(value)));
                                     } });
        return Ok<Remembered<T>, ComposeError>(Remembered<T>(owned.downgrade()));
    }

    template <bool Save, class T>
    auto open_state(Key key, T initial, EffectKeys dependencies = {}) -> ComposeResult<State<T>> {
        Option<SavedAddress> address;
        if constexpr (Save)
            if (saved_.item)
                address = Some(saved_.address(Key(key)));
        auto slot = draft_.memory<vui::state::Cell<T>>(
            address ? MemoryKind::SavedState : MemoryKind::State,
            rstd::move(key),
            [&]() -> ComposeResult<vui::state::Cell<T>> {
                if constexpr (Save) {
                    if (address && saved_.restore)
                        if (auto restored = saved_.restore->find(*address)) {
                            using Snapshot = vui::state::ValueSnapshot<T>;
                            if (restored->type() != rstd::any::TypeId::of<Snapshot>())
                                return Err(ComposeError(ComposeStage::Type));
                            const auto &value = restored->get<Snapshot>().value();
                            if constexpr (rstd::mtp::same_as<T, String>)
                                initial = value.clone();
                            else
                                initial = value;
                        }
                }
                auto observation = build_.observe(build_.local);
                if (observation.is_err())
                    return Err(observation.unwrap_err());
                auto cell = observation.unwrap()->cell(rstd::move(initial));
                if (cell.is_err())
                    return Err(state_error(cell.unwrap_err()));
                return Ok<vui::state::Cell<T>, ComposeError>(cell.unwrap());
            },
            rstd::move(dependencies));
        if (slot.is_err())
            return Err(slot.unwrap_err());
        auto owned = slot.unwrap();
        auto &cell = owned.get()->payload.get()->template get<vui::state::Cell<T>>();
        if constexpr (Save) {
            if (address && !saved_.read_only)
                draft_.saved_slots.push(
                    { address.unwrap(), owned.get(), [](ComposeBuild &build, const MemorySlot &source) -> ComposeResult<Rc<MemoryPayload>> {
                         const auto &cell = source.payload.get()->get<vui::state::Cell<T>>();
                         auto value = cell.value();
                         auto observation = build.observe(value.graph());
                         if (observation.is_err())
                             return Err(observation.unwrap_err());
                         auto snapshot = observation.unwrap()->read(value);
                         if (snapshot.is_err())
                             return Err(state_error(snapshot.unwrap_err()));
                         return Ok<Rc<MemoryPayload>, ComposeError>(make_composition_rc<MemoryPayload>(snapshot.unwrap()));
                     } });
        }
        return Ok<State<T>, ComposeError>(State<T>(owned.downgrade(), cell.value()));
    }

  public:
    class GroupGuard {
        CompositionContext *context_ {};
        usize depth_ {};

      public:
        GroupGuard(CompositionContext &context, usize depth) : context_(&context), depth_(depth) {}
        GroupGuard(const GroupGuard &) = delete;
        GroupGuard(GroupGuard &&other) : context_(rstd::exchange(other.context_, nullptr)), depth_(other.depth_) {}
        ~GroupGuard() {
            if (context_)
                context_->groups_.truncate(depth_);
        }
    };
    CompositionContext(ComposeBuild &build, ScopeDraft &draft, rstd::source_location source,
                       CompositionEnvironment environment = {}, SavedScopeCursor saved = {});
    CompositionContext(const CompositionContext &) = delete;
    auto source() const -> rstd::source_location { return source_; }
    auto session() -> UiSession & { return build_.session; }
    auto signal() const -> rstd::rc::Weak<ComposeSignal> { return build_.signal.downgrade(); }
    template <class F>
    void on_commit(F action) {
        add_commit_action(CommitAction::make(rstd::move(action)));
    }
    template <class F>
    auto on_change(Key key, EffectKeys dependencies, F action) -> ComposeResult<empty> {
        auto slot = draft_.memory<empty>(MemoryKind::Change, rstd::move(key), []() -> ComposeResult<empty> {
            return Ok(empty {});
        },
                                         rstd::move(dependencies));
        if (slot.is_err())
            return Err(slot.unwrap_err());
        // A speculative slot can be reused before its deferred action has run.
        if (!slot.unwrap()->committed)
            on_commit(rstd::move(action));
        return Ok(empty {});
    }
    struct Invocation {
        void *arguments;
        Element (*evaluate)(void *);
        Rc<ComponentParameters> (*parameters)(void *);
        Rc<ViewFunction> (*restart)(void *, Rc<ComponentParameters>);
        bool comparable {};
    };
    auto synchronous() const -> bool { return !draft_.precompose; }
#if LITO_FEAT_COMPOSE_STATISTICS
    void trace_lazy_content(rstd::source_location source, bool created) {
        if (build_.statistics_)
            build_.statistics_.get()->provider(source, build_.speculative || draft_.precompose, created);
    }
#endif
    auto invoke(CallIdentity identity, rstd::any::TypeId type, rstd::source_location source, Invocation invocation)
        -> Element;
    void observe(ObserverCall call);
    auto value_group(Serial site) -> GroupGuard;
    auto identity(Serial site) -> CallIdentity;
    auto slot(Serial site) -> Key { return identity(site).memory_key(); }
    auto slot(Key key) -> Key;
    auto group(Key key, Serial site, rstd::source_location source = {}) -> GroupGuard;
    template <class T, class F>
    auto remember(Key key, F make) -> ComposeResult<Remembered<T>> {
        return remember<T>(rstd::move(key), {}, rstd::move(make));
    }
    template <class T, class F>
    auto remember(Key key, EffectKeys dependencies, F make) -> ComposeResult<Remembered<T>> {
        auto slot = draft_.memory<T>(MemoryKind::Remember, rstd::move(key), rstd::move(make), rstd::move(dependencies));
        if (slot.is_err())
            return Err(slot.unwrap_err());
        return Ok<Remembered<T>, ComposeError>(Remembered<T>(slot.unwrap().downgrade()));
    }
    template <class T>
    auto state(Key key, T initial) -> ComposeResult<State<T>> {
        return open_state<false>(rstd::move(key), rstd::move(initial));
    }
    template <class T>
    auto state(Key key, EffectKeys dependencies, T initial) -> ComposeResult<State<T>> {
        return open_state<false>(rstd::move(key), rstd::move(initial), rstd::move(dependencies));
    }
    template <SaveableStateValue T>
    auto saved_state(Key key, T initial) -> ComposeResult<State<T>> {
        return open_state<true>(rstd::move(key), rstd::move(initial));
    }
    auto node(Key key) -> ComposeResult<NodeRef>;
    template <class T>
    auto read(const CompositionLocal<T> &local) -> ComposeResult<LocalSnapshot<T>> {
        auto value = read_local(local.fallback(), rstd::any::TypeId::of<T>());
        if (value.is_err())
            return Err(value.unwrap_err());
        return Ok<LocalSnapshot<T>, ComposeError>(LocalSnapshot<T>(rstd::move(value).unwrap()));
    }
    template <class T>
    auto read(vui::state::Value<T> value) -> ComposeResult<vui::state::ValueSnapshot<T>> {
        return read_snapshot(value, false);
    }
    template <class T>
    auto read_value(vui::state::Value<T> value) -> ComposeResult<typename InputTraits<T>::Stored> {
        auto result = read_snapshot(value, true);
        if (result.is_err())
            return Err(result.unwrap_err());
        return Ok(InputTraits<T>::capture(result->value()));
    }

  private:
    template <class T>
    auto read_snapshot(const vui::state::Value<T> &value, bool value_only) -> ComposeResult<vui::state::ValueSnapshot<T>> {
        auto observation = build_.observe(value.graph());
        if (observation.is_err())
            return Err(observation.unwrap_err());
        return read_tracked(*observation.unwrap(), value, {}, value_only);
    }

  public:
    template <class... Params>
    auto read(vui::state::KeyedStore<Params...> &store, const typename vui::state::KeyedStore<Params...>::Key &key)
        -> ComposeResult<vui::state::ValueSnapshot<typename vui::state::KeyedStore<Params...>::Record>> {
        auto observation = build_.observe(store.graph());
        if (observation.is_err())
            return Err(observation.unwrap_err());
        auto &batch = *observation.unwrap();
        auto observed = store.observe(batch, key);
        if (observed.is_err())
            return Err(state_error(observed.unwrap_err()));
        return read_tracked(batch, observed->value(), observed->lease(), false);
    }

  private:
    template <class T>
    auto read_tracked(vui::state::ObservationBatch &batch, const vui::state::Value<T> &value,
                      Rc<vui::state::StoreObservationLease> lease, bool value_only)
        -> ComposeResult<vui::state::ValueSnapshot<T>> {
        auto result = batch.read(value);
        if (result.is_err())
            return Err(state_error(result.unwrap_err()));
        if (auto tracked = track_read(batch, value.id(), rstd::move(lease), value_only ? result->version() : 0); tracked.is_err())
            return Err(tracked.unwrap_err());
        return Ok<vui::state::ValueSnapshot<T>, ComposeError>(result.unwrap());
    }
    auto track_read(vui::state::ObservationBatch &observation, vui::state::NodeId id,
                    Rc<vui::state::StoreObservationLease> lease, vui::state::Version version) -> ComposeResult<empty>;

  public:
    template <class F>
    auto effect(Key key, EffectKeys keys, F start, rstd::source_location source = rstd::source_location::current())
        -> ComposeResult<empty> {
        if (draft_.effects.len() >= usize(4096))
            return Err(ComposeError(ComposeStage::Limit));
        for (const auto &slot : draft_.effects)
            if (slot->key == key)
                return Err(ComposeError(ComposeStage::Key));
        for (const auto &slot : draft_.scope->effects)
            if (slot->key == key && slot->keys == keys && !draft_.scope->precomposed) {
                draft_.effects.push(slot.clone());
                return Ok(empty {});
            }
        draft_.effects.push(make_composition_rc<EffectSlot>(
            rstd::move(key),
            rstd::move(keys),
            make_composition_rc<EffectFunction>(rstd::move(start), source)));
        return Ok(empty {});
    }
};
namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
inline thread_local CompositionContext *active_context {};
class Activation {
    CompositionContext *previous_;

  public:
    explicit Activation(CompositionContext &context) : previous_(active_context) { active_context = &context; }
    Activation(const Activation &) = delete;
    ~Activation() { active_context = previous_; }
};
inline auto current() -> CompositionContext * { return active_context; }
}
class PrepareContext {
    ComposeBuild &build_;
    ComposeDraft &draft_;
    friend struct detail::SubcomposeSlotsAccess;

    auto subcompose_slots() -> SubcomposeSlots;

  public:
    PrepareContext(ComposeBuild &build, ComposeDraft &draft) : build_(build), draft_(draft) {}
    PrepareContext(const PrepareContext &) = delete;
    auto session() -> UiSession & { return build_.session; }
    auto document() -> UiDocument & { return build_.session.document(); }
    auto edit() -> UiEditBatch & { return build_.edit; }
    auto previous_style() const -> Option<NodeStyle>;
    template <class T>
    auto same_adapter(const T &config) const -> bool {
        if (draft_.fresh)
            return false;
        const auto &previous = element_data(draft_.instance->element).adapter;
        if (!previous || previous->type != rstd::any::TypeId::of<T>())
            return false;
        if constexpr (rstd::cmp::EqualityComparable<T>)
            return rstd::cmp::eq(*static_cast<const T *>(previous->value.deref().as_raw_ptr()), config);
        else
            return false;
    }
    void style(UiNodeRef id, NodeStyle value);
    template <class T>
    auto layout_adapter(Option<UiId> previous, NodeStyle style, const T &adapter) -> UiNodeRef {
        const auto node = previous ? edit().existing(*previous) : edit().create(LayoutKind::Custom, style);
        if (previous)
            this->style(node, style);
        if (!previous || !same_adapter(adapter))
            edit().layout(node, adapter);
        return node;
    }
    auto signal() -> rstd::rc::Weak<ComposeSignal> { return build_.signal.downgrade(); }
    auto created() const -> bool { return draft_.fresh; }
    auto first_activation() const -> bool { return !draft_.instance->native_active; }
    auto activating() const -> bool { return draft_.fresh || draft_.promoted; }
    auto source() const -> rstd::source_location { return element_data(draft_.element).source; }
    auto target() -> NodeRef { return NodeRef(draft_.instance->link.clone()); }
    auto detached_children() -> DetachedChildren;
    auto layout_subcompose_slots() -> SubcomposeSlots;
    void owns_children() { draft_.owns_children = true; }
    template <class T, class F>
    auto runtime(F make) -> ComposeResult<Rc<T>> {
        for (auto &payload : draft_.native)
            if (payload->type() == rstd::any::TypeId::of<T>())
                return Ok<Rc<T>, ComposeError>(static_cast<NativeValue<T> &>(*payload.get()).value.clone());
        auto made = make();
        if (made.is_err())
            return Err(made.unwrap_err());
        auto value = made.unwrap();
        draft_.native.push(Rc<NativePayload>(new NativeValue<T>(value.clone())));
        return Ok<Rc<T>, ComposeError>(rstd::move(value));
    }

    template <class F>
    void on_commit(F action) {
        if (!build_.speculative)
            build_.actions.push(CommitAction::make(rstd::move(action)));
    }
    template <class F>
    void on_prepared(F prepare) {
        build_.preparers.push(
            Box<rstd::dyn<rstd::FnMut<ComposeResult<empty>(UiDocument::PreparedEdit &)>>>::make(rstd::move(prepare)));
    }
    template <class F>
    void on_mount(F start, rstd::source_location source = rstd::source_location::current()) {
        if (activating())
            draft_.mounts.push(
                make_composition_rc<EffectSlot>(Key { draft_.mounts.len().to_primitive() }, EffectKeys {}, make_composition_rc<EffectFunction>(rstd::move(start), source)));
    }
    template <class T>
        requires rstd::Impled<T, Behavior>
    void behavior(UiNodeRef node, NodeStateKey role = {}) {
        if (build_.speculative || !first_activation())
            return;
        build_.behaviors.push(Box<rstd::dyn<rstd::FnMut<Result<empty, InputError>(
                                  EventRouter &,
                                  EventRouter::BehaviorEdit &,
                                  const UiDocument::PreparedEdit &)>>>::
                                  make([node, role](EventRouter &input, EventRouter::BehaviorEdit &edit, const UiDocument::PreparedEdit &document) {
                                      return input.prepare_behavior<T>(edit, document, node, role);
                                  }));
    }
};
auto compatible(const ElementData &a, const ElementData &b) -> bool;
inline auto identified(const ElementData &value) -> bool {
    return value.kind == ElementKind::Movable || value.sibling_key().is_some() || value.sibling_identity().is_some();
}
auto same_identity(const ElementData &a, const ElementData &b) -> bool;

class CompositionRuntime {
    friend class Composition;
    friend class DetachedChildren;
    friend class SubcomposeSlots;
    struct RootTag {};
    UiId mount_;
    UiTreeOwner children_claim_;
    rstd::rc::Weak<CompositionRuntime> weak_;
    vui::state::Graph graph_;
    Rc<SlotTable> slots_;
    Rc<ViewFunction> content_;
    rstd::source_location content_source_;
    Serial attempt_ {};
    Option<CommitReport> last_;
    struct LayoutRound {
        Serial base;
        usize precompose_budget { 16 };
        ComposeBuild build;
        LayoutRound(UiSession &session, CompositionRuntime &owner);
    };
    Option<Box<LayoutRound>> layout_round_;
    RecomposeTrace trace_;
    usize trace_capacity_ {};
    Serial trace_generation_ {};
#if LITO_FEAT_COMPOSE_STATISTICS
    rstd::rc::Weak<detail::StatisticsState> statistics_;
#endif
    void stage_trace(ComposeBuild &) const;
    void publish_trace(ComposeBuild &, Serial revision);
    static void cleanup(const Rc<ComposeInstance> &instance, const ComposeBuild *retained = nullptr);
    static void invalidate_links(const Rc<ComposeInstance> &instance, const ComposeBuild *retained = nullptr);
    static void native_roots(const ComposeInstance &instance, Vec<UiId> &result, bool covered = false);
    struct OldScope {
        Rc<ScopeState> scope;
        MemoryVector<Rc<MemorySlot>> memories { composition_allocator() };
        MemoryVector<Rc<EffectSlot>> effects { composition_allocator() };
        MemoryVector<DependencyRead> reads { composition_allocator() };
    };
    struct Resolution {
        const ComposeBuild &build;
        Vec<Element> old_elements;
        rstd::collections::HashMap<Serial, Serial> references;
        rstd::collections::HashMap<Serial, const ComposeInstance *> released;
        usize scopes {};
        auto validate() const -> ComposeResult<empty>;
        void release(SlotTable &slots) const;
    };
    static auto resolve(ComposeDraft &draft, const UiDocument::PreparedEdit &prepared, Resolution &resolution)
        -> ComposeResult<empty>;
    auto commit(ComposeDraft &draft, MemoryVector<OldScope> &old, Serial parent, usize position, UiCollectTrace *trace,
                bool speculative = false, const rstd::source_location *component = nullptr)
        -> bool;
    void park(const Rc<ComposeInstance> &instance, const ComposeBuild &retained);
    auto submit_slots(const ComposeInstance &, Vec<SubcomposeSlot>, CommitAction, LazyWindowCause) -> ComposeResult<empty>;
    auto measure_slot(UiSession &, Rc<ComposeInstance>, SubcompositionRequest, Element, CommitAction)
        -> Result<Option<LayoutSubcompositionDraft>, UiError>;
    auto finish_layout_round(UiSession &, bool commit) -> Result<empty, UiError>;
    auto publish_detached(ComposeBuild &, ComposeDraft &, Serial parent, usize position, UiCommitReport &) -> bool;
    auto prepare_detached(UiSession &, ComposeInstance &, Element) -> bool;
    void cancel_detached(UiSession &, ComposeInstance &, const Key &);
    void prepare_native(ComposeDraft &draft, UiSession &session, UiCommitReport &report, usize &budget);
    auto publish_modifier_environment(const ComposeDraft &) -> ComposeResult<empty>;
    void activate(ComposeDraft &draft, CommittedContext &context);
    static auto locate(ComposeDraft &draft, UiNodeRef ref, ComposeError &error) -> bool;
    auto perform(UiSession &session, ComposeBuild &) -> ComposeResult<CommitReport>;
    auto update_build(UiSession &, ComposeBuild &) -> Result<empty, UiError>;

  public:
    Rc<ComposeSignal> signal;
    CompositionRuntime(UiDocument &document, UiId mount, UiTreeOwner claim);
    auto pending() const -> bool;
    auto update(UiSession &session) -> Result<empty, UiError>;
    template <class F>
    void content(F evaluate, rstd::source_location source) {
        content_ = make_composition_rc<ViewFunction>(rstd::move(evaluate));
        content_source_ = source;
        signal.get()->source = source;
        invalidate(ScopeInvalidation::Content);
    }
    void invalidate(ScopeInvalidation cause = ScopeInvalidation::Explicit);
    void retry_effects();
    void close(UiSession &session);
    auto last_result() const -> Option<ComposeResult<CommitReport>>;
    auto take_diagnostics() -> ComposeDiagnostics;
    void enable_recompose_trace(usize capacity);
    auto drain_recompose_trace() -> RecomposeTrace { return rstd::exchange(trace_, RecomposeTrace {}); }
};
class Composition {
    Rc<CompositionRuntime> runtime_;
    Binding binding_;
    Composition(Rc<CompositionRuntime> runtime, Binding binding);

  public:
    static auto create(UiSession &session, UiId mount) -> ComposeResult<Composition>;
    Composition(const Composition &) = delete;
    Composition(Composition &&) = default;
    auto operator=(Composition &&other) -> Composition & {
        if (this != &other) {
            close();
            runtime_ = rstd::move(other.runtime_);
            binding_ = rstd::move(other.binding_);
        }
        return *this;
    }
    ~Composition();
    void close();
    template <class F>
        requires requires(F &view, CompositionContext &context) {
            { view(context) } -> rstd::mtp::convertible_to<Element>;
        }
    auto set_content(F evaluate, rstd::source_location source = rstd::source_location::current())
        -> ComposeResult<empty> {
        if (!runtime_ || runtime_->signal->closed)
            return Err(ComposeError(ComposeStage::Closed));
        runtime_.get()->content(rstd::move(evaluate), source);
        return Ok(empty {});
    }
    auto set_content(Element value, rstd::source_location source = rstd::source_location::current())
        -> ComposeResult<empty>;
    void invalidate();
    void retry_effects();
    auto last_result() const -> Option<ComposeResult<CommitReport>>;
    auto take_diagnostics() -> ComposeDiagnostics;
    // Scans committed slots on demand. Unowned and stale node IDs have no source.
    auto node_source(UiId node) const -> Option<NodeSource>;
    auto start_statistics(StatisticsOptions = {}) -> Option<StatisticsSession>;
    // Reconfiguring clears buffered entries. Zero disables tracing.
    void enable_recompose_trace(usize capacity = usize(4096));
    // Drain between updates. Failed publications are not recorded.
    auto drain_recompose_trace() -> RecomposeTrace;
};
} // namespace vui::compose

export extern template auto vui::compose::CompositionContext::state<bool>(vui::compose::Key, bool)
    -> vui::compose::ComposeResult<vui::compose::State<bool>>;
export extern template auto vui::compose::CompositionContext::read<bool>(vui::state::Value<bool>)
    -> vui::compose::ComposeResult<vui::state::ValueSnapshot<bool>>;

namespace vui::compose::detail {
struct SubcomposeSlotsAccess {
    template <class F>
    static auto bind(PrepareContext &context, F seed) -> ComposeResult<SubcomposeSlots> {
        auto &draft = context.draft_;
        if (context.activating() || element_data(draft.instance->element).adapter.get() != element_data(draft.element).adapter.get()) {
            auto slots = seed(!context.build_.speculative);
            if (slots.is_err())
                return Err(slots.unwrap_err());
            draft.slot_seeds = Some(slots.unwrap());
        }
        return Ok(context.subcompose_slots());
    }
};
} // namespace vui::compose::detail
