export module vui:state.bindings;
import :state.graph;
import :state.observation;
import :document.interface;
using namespace rstd::prelude;
using rstd::rc::Rc;

namespace vui::detail {
class PendingStateBindings {
    struct Priority {
        Serial round, first;
        bool automatic;
        auto operator<(const Priority &other) const -> bool {
            if (round != other.round)
                return round < other.round;
            if (automatic != other.automatic)
                return !automatic;
            return first < other.first;
        }
    };
    struct Group {
        Priority priority;
        rstd::collections::BTreeSet<Serial> slots;
    };
    rstd::collections::BTreeMap<state::Version, Group> groups_;
    rstd::collections::BTreeMap<Priority, state::Version> order_;

    void change_first(Group &group, state::Version graph, Serial first) {
        order_.remove(group.priority);
        group.priority.first = first;
        order_.insert(group.priority, graph);
    }

  public:
    auto is_empty() const -> bool { return order_.is_empty(); }
    void clear() {
        order_.clear();
        groups_.clear();
    }
    void enqueue(state::Version graph, Serial key, Serial round) {
        if (auto existing = groups_.get_mut(graph)) {
            auto &group = **existing;
            group.slots.insert(key);
            if (key < group.priority.first)
                change_first(group, graph, key);
            return;
        }
        Group group { { round, key, !graph }, {} };
        group.slots.insert(key);
        order_.insert(group.priority, graph);
        groups_.insert(graph, rstd::move(group));
    }
    void remove(state::Version graph, Serial key) {
        auto entry = groups_.get_mut(graph).unwrap();
        auto &group = *entry;
        group.slots.remove(key);
        if (group.slots.is_empty()) {
            order_.remove(group.priority);
            groups_.remove(graph);
        } else if (key == group.priority.first)
            change_first(group, graph, *group.slots.first().unwrap());
    }
    auto pop_group() -> rstd::collections::BTreeSet<Serial> {
        auto next = order_.pop_first().unwrap();
        return groups_.remove(next.get<1>()).unwrap().slots;
    }
};
} // namespace vui::detail

export namespace vui {
struct StateBindingError {
    Option<UiError> ui;
    Option<state::StateError> state;
};
struct StateBindingDiagnostic {
    state::NodeId source;
    UiId target;
    StateBindingError error;
};
struct StateBindingStats {
    Serial invalidations {}, reads {}, applied {}, skipped {}, cancelled {}, errors {};
    usize active {};
    Serial visited {};
};
class StateUpdateContext {
    UiDocument &document_;
    BindingGuard guard_;

  public:
    StateUpdateContext(UiDocument &document, BindingGuard guard) : document_(document), guard_(rstd::move(guard)) {}
    auto document() -> UiDocument & { return document_; }
    auto guard() const -> BindingGuard { return guard_; }
};
struct StateBindingSlot;
struct StateBindingOwner {
    bool open { true }, draining {}, wake_requested {};
    Option<FrameWaker> waker;
    Serial next { 1 }, round {};
    rstd::collections::BTreeMap<Serial, Rc<StateBindingSlot>> slots;
    detail::PendingStateBindings pending;
    Vec<StateBindingDiagnostic> diagnostics;
    StateBindingStats stats;
    void wake() {
        if (!open || !waker || wake_requested)
            return;
        const auto result = waker->request();
        wake_requested = result == FrameWakeResult::Queued || result == FrameWakeResult::Coalesced;
    }
    void report(StateBindingDiagnostic diagnostic) {
        ++stats.errors;
        if (diagnostics.len() >= usize(256))
            diagnostics.remove(usize());
        diagnostics.push(rstd::move(diagnostic));
    }
};
struct StateBindingSlot {
    BindingGuard lifetime;
    rstd::rc::Weak<StateBindingOwner> owner;
    Serial key {};
    Option<state::Version> queued_graph;
    bool cancelled {}, applied {};
    Serial generation { 1 };
    state::Version version {};
    Option<state::StateError> last_error;
    StateBindingSlot(BindingGuard guard, rstd::rc::Weak<StateBindingOwner> scope)
        : lifetime(rstd::move(guard)), owner(rstd::move(scope)) {}
    virtual ~StateBindingSlot() = default;
    virtual auto graph() const -> state::GraphView { return {}; }
    virtual auto source_id() const -> state::NodeId { return {}; }
    virtual auto target_id() const -> UiId { return {}; }
    virtual auto ready() const -> bool { return !cancelled && lifetime.alive(); }
    virtual auto property() const -> bool { return false; }
    virtual auto prepare(state::ReadBatch &, UiValueBatch &) -> Result<bool, state::StateError> = 0;
    virtual auto complete(UiDocument &) -> Result<empty, UiError> = 0;
    virtual void discard() = 0;
    virtual void release() = 0;
    auto active() const -> bool { return !cancelled && lifetime.alive(); }
    void cancel() {
        if (cancelled)
            return;
        cancelled = true;
        if (auto scope = owner.upgrade(); scope && key) {
            auto &registry = *scope->get();
            if (registry.open) {
                if (auto graph = queued_graph.take())
                    registry.pending.remove(*graph, key);
                registry.slots.remove(key);
                if (registry.pending.is_empty())
                    registry.wake_requested = false;
            }
            registry.stats.active = registry.slots.len();
            ++registry.stats.cancelled;
        }
        release();
        lifetime.disconnect();
    }
    void mark(bool retry = false) {
        auto scope = owner.upgrade();
        if (!scope || !(*scope)->open || !key || !active())
            return;
        auto &registry = *scope->get();
        if (!retry)
            ++registry.stats.invalidations;
        const auto graph = source_id().graph;
        if (queued_graph) {
            if (*queued_graph == graph)
                return;
            registry.pending.remove(*queued_graph, key);
            queued_graph = None();
        }
        if (ready()) {
            registry.pending.enqueue(graph, key, registry.round);
            queued_graph = Some(state::Version(graph));
            if (!registry.draining)
                registry.wake();
        }
    }
    void failure(state::StateError error) {
        discard();
        if (last_error == Some(error))
            return;
        last_error = Some(error);
        auto scope = owner.upgrade();
        if (scope.is_some())
            scope->get()->report({ source_id(), target_id(), { {}, Some(error) } });
    }
};
template <class T>
struct TypedStateSlot : StateBindingSlot {
    state::Value<T> source;
    state::Subscription subscription;
    Option<state::ValueSnapshot<T>> prepared;
    TypedStateSlot(state::Value<T> value, BindingGuard guard, rstd::rc::Weak<StateBindingOwner> scope)
        : StateBindingSlot(rstd::move(guard), rstd::move(scope)), source(rstd::move(value)) {}
    auto graph() const -> state::GraphView override { return source.graph(); }
    auto source_id() const -> state::NodeId override { return source.id(); }
    auto connect(const Rc<StateBindingSlot> &self, state::Value<T> value) -> Result<empty, state::StateError> {
        auto next = value.graph().watch(value, [weak = self.downgrade()](state::Invalidation) {
            auto slot = weak.upgrade();
            if (slot.is_some())
                slot->get()->mark();
        });
        if (next.is_err())
            return Err(next.unwrap_err());
        subscription = next.unwrap();
        source = rstd::move(value);
        ++generation;
        applied = false;
        last_error = None();
        discard();
        if (key)
            mark();
        return Ok(empty {});
    }
    auto stage(state::ReadBatch &batch) -> Result<bool, state::StateError> {
        auto result = batch.read(source);
        if (result.is_err())
            return Err(result.unwrap_err());
        auto snapshot = result.unwrap();
        last_error = None();
        if (applied && snapshot.version() == version)
            return Ok(false);
        prepared = Some(rstd::move(snapshot));
        return Ok(true);
    }
    void accepted() {
        if (prepared.is_some())
            version = prepared->version();
        prepared = None();
        applied = true;
    }
    void discard() override { prepared = None(); }
};
template <class T>
struct PropertyStateSlot final : TypedStateSlot<T> {
    UiPropertyTarget<T> target;
    UiValueWriter<T> writer;
    UiTargetSubscription target_watch;
    bool mounted {};
    Serial mount_generation {};
    PropertyStateSlot(state::Value<T> source, BindingGuard guard, rstd::rc::Weak<StateBindingOwner> owner,
                      UiPropertyTarget<T> destination, UiValueWriter<T> output)
        : TypedStateSlot<T>(rstd::move(source), rstd::move(guard), rstd::move(owner)), target(rstd::move(destination)),
          writer(rstd::move(output)) {
        auto status = target.status();
        mounted = status.mounted;
        mount_generation = status.generation;
    }
    auto target_id() const -> UiId override { return target.node(); }
    auto ready() const -> bool override { return this->active() && target.status().mounted; }
    auto property() const -> bool override { return true; }
    void target_changed(UiTargetStatus status) {
        if (!status.valid || (mounted && (!status.mounted || status.generation != mount_generation))) {
            this->cancel();
            return;
        }
        if (!mounted && status.mounted) {
            mounted = true;
            mount_generation = status.generation;
            this->mark();
        }
    }
    auto prepare(state::ReadBatch &reads, UiValueBatch &batch) -> Result<bool, state::StateError> override {
        auto staged = this->stage(reads);
        if (staged.is_err())
            return Err(staged.unwrap_err());
        if (staged.unwrap()) {
            batch.set(writer, this->prepared->value());
            return Ok(true);
        }
        return Ok(false);
    }
    auto complete(UiDocument &) -> Result<empty, UiError> override {
        this->accepted();
        return Ok(empty {});
    }
    void release() override {
        this->subscription.disconnect();
        target_watch.disconnect();
        writer.release();
        this->discard();
    }
};
template <class T>
struct EffectStateSlot final : TypedStateSlot<T> {
    Box<rstd::dyn<rstd::FnMut<Result<empty, UiError>(StateUpdateContext &, const T &)>>> callback;
    template <class F>
    EffectStateSlot(state::Value<T> value, BindingGuard guard, rstd::rc::Weak<StateBindingOwner> owner, F update)
        : TypedStateSlot<T>(rstd::move(value), rstd::move(guard), rstd::move(owner)),
          callback(Box<rstd::dyn<rstd::FnMut<Result<empty, UiError>(StateUpdateContext &, const T &)>>>::make(
              rstd::move(update))) {}
    auto prepare(state::ReadBatch &reads, UiValueBatch &) -> Result<bool, state::StateError> override {
        return this->stage(reads);
    }
    auto complete(UiDocument &document) -> Result<empty, UiError> override {
        auto protection = state::protect_writes(this->graph());
        if (protection.is_err())
            return Err(UiError::Cancelled);
        auto guard = protection.unwrap();
        StateUpdateContext context(document, this->lifetime);
        // Keep the callback's immutable input alive if it disconnects its own binding.
        auto snapshot = rstd::move(*this->prepared);
        this->prepared = None();
        this->version = snapshot.version();
        this->applied = true;
        return callback->operator()(context, snapshot.value());
    }
    void release() override {
        this->subscription.disconnect();
        this->discard();
    }
};
template <class Read>
concept StateProjection = requires(Read &read) {
    { read() } -> rstd::mtp::same_as<Result<typename decltype(read())::value_type, state::StateError>>;
    requires !rstd::mtp::is_ref<typename decltype(read())::value_type>;
};
template <StateProjection Read, class Apply>
struct ReadStateSlot final : StateBindingSlot {
    using Value = typename decltype(rstd::mtp::declval<Read &>()())::value_type;
    Read read;
    Apply apply;
    state::ReadObservation observation;
    Option<Value> prepared, previous;

    ReadStateSlot(BindingGuard guard, rstd::rc::Weak<StateBindingOwner> owner, Read read, Apply apply)
        : StateBindingSlot(rstd::move(guard), rstd::move(owner)), read(rstd::move(read)), apply(rstd::move(apply)) {}
    auto prepare(state::ReadBatch &, UiValueBatch &) -> Result<bool, state::StateError> override {
        auto value = observation.observe_reads(read);
        if (value.is_err())
            return Err(value.unwrap_err());
        last_error = None();
        if constexpr (requires(const Value &a, const Value &b) { a == b; })
            if (applied && previous && *previous == *value)
                return Ok(false);
        prepared.insert(rstd::move(value).unwrap());
        return Ok(true);
    }
    auto complete(UiDocument &document) -> Result<empty, UiError> override {
        StateUpdateContext context(document, lifetime);
        auto value = prepared.take().unwrap();
        applied = true;
        auto result = apply(context, static_cast<const Value &>(value));
        if constexpr (requires(const Value &a, const Value &b) { a == b; })
            if (!cancelled && applied && result.is_ok())
                previous.insert(rstd::move(value));
        return result;
    }
    void discard() override { prepared = None(); }
    void release() override {
        observation.clear();
        previous = None();
        discard();
    }
};
template <class T>
class StateBinding {
    Binding lifetime_;
    Rc<StateBindingSlot> slot_;
    friend class UiStateBindings;
    StateBinding(Binding lifetime, Rc<StateBindingSlot> slot)
        : lifetime_(rstd::move(lifetime)), slot_(rstd::move(slot)) {}

  public:
    StateBinding() = default;
    StateBinding(const StateBinding &) = delete;
    StateBinding(StateBinding &&) = default;
    auto operator=(StateBinding &&other) -> StateBinding & {
        if (this != &other) {
            disconnect();
            lifetime_ = rstd::move(other.lifetime_);
            slot_ = rstd::move(other.slot_);
        }
        return *this;
    }
    ~StateBinding() { disconnect(); }
    auto guard() const -> BindingGuard { return lifetime_.guard(); }
    auto alive() const -> bool { return lifetime_.alive() && slot_ && slot_->active(); }
    void disconnect() {
        if (slot_)
            slot_.get()->cancel();
        lifetime_.disconnect();
    }
    auto refresh(bool force_apply = true) -> Result<empty, StateBindingError> {
        if (!alive())
            return Err(StateBindingError { Some(UiError::Cancelled), {} });
        ++slot_.get()->generation;
        if (force_apply)
            slot_.get()->applied = false;
        slot_.get()->mark();
        return Ok(empty {});
    }
    auto replace_source(state::Value<T> source) -> Result<empty, StateBindingError>
        requires(!rstd::mtp::same_as<T, void>)
    {
        if (!alive())
            return Err(StateBindingError { Some(UiError::Cancelled), {} });
        auto result = static_cast<TypedStateSlot<T> *>(slot_.get())->connect(slot_, rstd::move(source));
        if (result.is_err())
            return Err(StateBindingError { {}, Some(result.unwrap_err()) });
        return Ok(empty {});
    }
};
using ReadBinding = StateBinding<void>;
struct StateDrainResult {
    usize groups {};
    bool pending {};
};
class UiStateBindings {
    UiDocument &document_;
    BindingGuard document_lifetime_ { document_.lifetime() };
    Rc<StateBindingOwner> owner_ { rstd::rc::make_rc<StateBindingOwner>() };
    auto available() -> Option<UiError> {
        if (!owner_->open || !document_lifetime_.alive())
            return Some(UiError::Cancelled);
        if (owner_->slots.len() >= usize(4096) || owner_->next == ~Serial {})
            return Some(UiError::Limit);
        return None();
    }
    void attach(Rc<StateBindingSlot> &slot) {
        auto &registry = *owner_.get();
        slot.get()->key = registry.next++;
        registry.slots.insert(slot->key, slot.clone());
        registry.stats.active = registry.slots.len();
        slot->lifetime.notify_disconnect([weak = slot.downgrade()] {
            if (auto binding = weak.upgrade())
                binding->get()->cancel();
        });
        slot.get()->mark();
    }

    struct Group {
        state::GraphView graph;
        Vec<Rc<StateBindingSlot>> slots;
    };
    auto take_pending(bool strict, usize budget) -> Vec<Group> {
        auto &registry = *owner_.get();
        ++registry.round;
        Vec<Group> groups;
        while (!registry.pending.is_empty() && (strict || groups.len() < budget)) {
            auto keys = registry.pending.pop_group();
            Group group;
            group.slots.reserve(keys.len());
            auto entries = keys.iter();
            while (auto key = entries.next()) {
                auto slot = *registry.slots.get(**key).unwrap();
                ++registry.stats.visited;
                slot.get()->queued_graph = None();
                group.slots.push(rstd::move(slot));
            }
            group.graph = group.slots[usize()]->graph();
            groups.push(rstd::move(group));
        }
        return groups;
    }
    auto current(const StateBindingSlot &slot) const -> bool {
        return slot.active() && !slot.queued_graph;
    }
    void run_group(Group &group, state::ReadBatch &reads) {
        Vec<Rc<StateBindingSlot>> properties, staged;
        const auto epoch = reads.epoch();
        UiValueBatch batch;
        for (auto &slot : group.slots) {
            if (!current(*slot))
                continue;
            ++owner_.get()->stats.reads;
            auto value = slot.get()->prepare(reads, batch);
            if (!current(*slot))
                slot.get()->discard();
            else if (value.is_err())
                slot.get()->failure(value.unwrap_err());
            else if (!value.unwrap())
                ++owner_.get()->stats.skipped;
            else {
                staged.push(slot.clone());
                if (slot->property())
                    properties.push(slot.clone());
            }
        }
        reads.finish();
        auto retry = [&] {
            for (auto &slot : staged) {
                slot.get()->discard();
                slot.get()->mark(true);
            }
        };
        if (group.graph.id()) {
            auto now = group.graph.epoch();
            if (now.is_err() || now.unwrap() != epoch)
                return retry();
        }
        if (!properties.is_empty()) {
            auto applied = document_.apply_values(rstd::move(batch));
            if (applied.is_err()) {
                auto error = applied.unwrap_err();
                if (error.index < properties.len()) {
                    auto failed = properties[error.index];
                    owner_.get()->report({ failed->source_id(), failed->target_id(), { Some(error.error), {} } });
                    failed.get()->cancel();
                }
                return retry();
            }
            owner_.get()->stats.applied += applied.unwrap().to_primitive();
        }
        for (auto &slot : staged) {
            if (!current(*slot)) {
                slot.get()->discard();
                continue;
            }
            auto generation = slot->generation;
            auto completed = slot.get()->complete(document_);
            if (completed.is_err() && slot->active() && slot->generation == generation) {
                owner_.get()->report({ slot->source_id(), slot->target_id(), { Some(completed.unwrap_err()), {} } });
                slot.get()->cancel();
            }
        }
    }

  public:
    explicit UiStateBindings(UiDocument &document) : document_(document) {}
    UiStateBindings(const UiStateBindings &) = delete;
    ~UiStateBindings() { close(); }
    template <class T>
    auto bind(UiPropertyTarget<T> target, state::Value<T> value) -> Result<StateBinding<T>, StateBindingError> {
        if (auto error = available(); error.is_some())
            return Err(StateBindingError { error, {} });
        auto claimed = document_.claim_value_writer(target);
        if (claimed.is_err())
            return Err(StateBindingError { Some(claimed.unwrap_err()), {} });
        auto lifetime = document_.bindings().make();
        Rc<StateBindingSlot> concrete(
            new PropertyStateSlot<T>(value, lifetime.guard(), owner_.downgrade(), target, claimed.unwrap()));
        auto typed = static_cast<PropertyStateSlot<T> *>(concrete.get());
        auto connected = typed->connect(concrete, rstd::move(value));
        if (connected.is_err())
            return Err(StateBindingError { {}, Some(connected.unwrap_err()) });
        auto observed = document_.observe_target(target, [weak = concrete.downgrade()](UiTargetStatus status) {
            auto slot = weak.upgrade();
            if (slot.is_some())
                static_cast<PropertyStateSlot<T> *>(slot->get())->target_changed(status);
        });
        if (observed.is_err())
            return Err(StateBindingError { Some(observed.unwrap_err()), {} });
        typed->target_watch = observed.unwrap();
        attach(concrete);
        return Ok(StateBinding<T>(rstd::move(lifetime), rstd::move(concrete)));
    }
    template <class T, class F>
    auto watch(state::Value<T> value, F callback) -> Result<StateBinding<T>, StateBindingError> {
        if (auto error = available(); error.is_some())
            return Err(StateBindingError { error, {} });
        auto lifetime = document_.bindings().make();
        Rc<StateBindingSlot> concrete(
            new EffectStateSlot<T>(value, lifetime.guard(), owner_.downgrade(), rstd::move(callback)));
        auto connected = static_cast<TypedStateSlot<T> *>(concrete.get())->connect(concrete, rstd::move(value));
        if (connected.is_err())
            return Err(StateBindingError { {}, Some(connected.unwrap_err()) });
        attach(concrete);
        return Ok(StateBinding<T>(rstd::move(lifetime), rstd::move(concrete)));
    }
    template <StateProjection Read, class Apply>
    auto watch_reads(Read read, Apply apply) -> Result<ReadBinding, StateBindingError> {
        if (auto error = available(); error.is_some())
            return Err(StateBindingError { error, {} });
        auto lifetime = document_.bindings().make();
        auto *slot = new ReadStateSlot<Read, Apply>(lifetime.guard(), owner_.downgrade(), rstd::move(read), rstd::move(apply));
        Rc<StateBindingSlot> concrete(slot);
        slot->observation = state::ReadObservation([weak = concrete.downgrade()](state::Invalidation) {
            if (auto binding = weak.upgrade())
                binding->get()->mark();
        });
        attach(concrete);
        return Ok(ReadBinding(rstd::move(lifetime), rstd::move(concrete)));
    }
    auto pending() const -> bool {
        return owner_->open && document_lifetime_.alive() && !owner_->pending.is_empty();
    }
    auto drain(bool strict = false, usize group_budget = usize(16)) -> Result<StateDrainResult, UiError> {
        if (!owner_->open || !document_lifetime_.alive())
            return Err(UiError::Cancelled);
        if (owner_->draining)
            return Err(UiError::Routing);
        owner_.get()->wake_requested = false;
        owner_.get()->draining = true;
        struct Guard {
            StateBindingOwner &owner;
            ~Guard() { owner.draining = false; }
        } guard { *owner_.get() };
        StateDrainResult result;
        if (owner_->pending.is_empty())
            return Ok(result);
        auto groups = take_pending(strict, group_budget);
        Group *automatic {};
        for (auto &group : groups) {
            ++result.groups;
            if (!group.graph.id()) {
                automatic = &group;
                continue;
            }
            auto started = state::begin_read(group.graph);
            if (started.is_err()) {
                for (auto &slot : group.slots)
                    if (current(*slot))
                        slot.get()->failure(started.unwrap_err());
                continue;
            }
            run_group(group, *started);
        }
        // Multi-source projections run after the selected property batches, without an open graph read.
        if (automatic) {
            state::ReadBatch reads;
            run_group(*automatic, reads);
        }
        result.pending = pending();
        if (result.pending)
            owner_.get()->wake();
        return Ok(result);
    }
    void set_waker(Option<FrameWaker> waker) {
        owner_.get()->waker = rstd::move(waker);
        owner_.get()->wake_requested = false;
        if (pending())
            owner_.get()->wake();
    }
    auto stats() const -> StateBindingStats { return owner_->stats; }
    auto take_diagnostics() -> Vec<StateBindingDiagnostic> { return rstd::exchange(owner_.get()->diagnostics, {}); }
    void close() {
        if (!owner_->open)
            return;
        owner_.get()->open = false;
        owner_.get()->waker = None();
        owner_.get()->pending.clear();
        while (auto entry = owner_.get()->slots.pop_first())
            entry->get<1>().get()->cancel();
        owner_.get()->stats.active = usize();
    }
};
} // namespace vui
