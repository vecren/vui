export module vui:state.graph;
import rstd;
import :state.tracking;
import :memory;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui::state {
struct NodeId {
    Version graph {}, generation {};
    usize slot {};
    friend bool operator==(NodeId, NodeId) = default;
};
enum class StateError {
    Closed,
    SourceGone,
    WrongGraph,
    WrongThread,
    TypeMismatch,
    UndeclaredDependency,
    Cycle,
    Reentrant,
    Capacity,
    Evaluation
};
enum class InvalidationReason { Changed,
                                SourceGone,
                                Closed };
struct Invalidation {
    NodeId value;
    Version epoch;
    InvalidationReason reason;
    bool computed {};
};
struct GraphLimits {
    usize nodes { 4096 }, edges { 16384 }, observers { 4096 };
    usize evaluation_depth { 256 };
};
struct GraphStats {
    Version commits {}, evaluations {}, cache_hits {}, invalidations {}, notifications {};
    usize nodes {}, edges {}, observers {};
    Version observer_visits {}, retirement_visits {};
};
struct NodeOptions {
    String name;
};
struct StateDiagnostic {
    StateError error;
    NodeId value;
    Vec<NodeId> path;
    String name;
};
using SharedValue = Rc<rstd::dyn<rstd::any::Any>>;
template <class T>
auto store(T value) -> SharedValue {
    return rstd::rc::make_rc_in<rstd::dyn<rstd::any::Any>>(memory_allocator(MemoryKind::Composition), rstd::move(value));
}
template <class T>
class ValueSnapshot {
    SharedValue value_;
    Version version_ {}, epoch_ {};
    friend class EvalContext;
    friend class ReadBatch;
    friend class ObservationBatch;
    friend class GraphUpdate;
    template <class T_>
    friend class Cell;
    ValueSnapshot(SharedValue value, Version version, Version epoch)
        : value_(rstd::move(value)), version_(version), epoch_(epoch) {}

  public:
    auto value() const -> const T & { return *rstd::any::downcast_ref<T>(value_.deref()).unwrap(); }
    auto operator->() const & -> const T * { return &value(); }
    auto operator->() const && -> const T * = delete;
    auto shares_value(const ValueSnapshot &other) const -> bool { return SharedValue::ptr_eq(value_, other.value_); }
    auto version() const -> Version { return version_; }
    auto epoch() const -> Version { return epoch_; }
};
class EvalContext;
struct GraphData;
template <class T>
class Value;
template <class T>
class Cell;
template <class T>
class Computed;
template <class K, class V, class Hash, class KeyEqual, class Equal>
class KeyedStore;
class GraphView;
class ReadBatch;
class GraphUpdate;
class StateWriteGuard;
class ObservationBatch;
struct Dependency {
    NodeId id;
};
class Dependencies {
    Vec<Dependency> values_;
    bool automatic_ {};

  public:
    static auto automatic() -> Dependencies {
        Dependencies result;
        result.automatic_ = true;
        return result;
    }
    auto is_automatic() const -> bool { return automatic_; }
    template <class... T>
    static auto manual(const Value<T> &...values) -> Dependencies {
        Dependencies result;
        (result.values_.push(values.dependency()), ...);
        return result;
    }
    auto values() const -> slice<Dependency> { return values_.as_slice(); }
};
struct Observer {
    NodeId value;
    Version order {};
    usize registry_index {}, node_index {};
    bool active { true }, pending {}, computed {};
    InvalidationReason reason { InvalidationReason::Changed };
    Box<rstd::dyn<rstd::FnMut<void(Invalidation)>>, rstd::alloc::SharedAllocator> schedule;
    template <class F>
    Observer(NodeId id, F callback)
        : value(id), schedule(decltype(schedule)::make_in(memory_allocator(MemoryKind::Composition),
                                                          rstd::move(callback))) {}
};
class Subscription {
    Rc<Observer> observer_;
    rstd::rc::Weak<GraphData> graph_;
    friend class GraphView;
    friend class ObservationBatch;
    Subscription(Rc<Observer> observer, rstd::rc::Weak<GraphData> graph);

  public:
    Subscription() = default;
    Subscription(const Subscription &) = delete;
    Subscription(Subscription &&) = default;
    auto operator=(Subscription &&other) -> Subscription &;
    ~Subscription();
    void disconnect();
    auto alive() const -> bool { return observer_ && observer_->active; }
    auto graph() const -> GraphView;
};
struct GraphEdge {
    NodeId id;
    rstd::rc::Weak<GraphData> remote;
};
struct Node {
    NodeId id;
    String name;
    rstd::any::TypeId type;
    SharedValue current;
    Option<StateError> error;
    Version version { 1 }, marked {};
    bool dirty {}, force {}, evaluated {}, retire {}, source {}, automatic {};
    // A failed evaluation appends recovery edges after the last successful dependency set.
    usize committed_dependencies {};
    Vec<GraphEdge> dependencies, consumers;
    Vec<Rc<Observer>> watchers;
    usize reserved_watchers {};
    Vec<Version> versions;
    Option<Box<rstd::dyn<rstd::FnMut<Result<SharedValue, StateError>(EvalContext &)>>>> evaluate;
    using Comparison = Box<rstd::dyn<rstd::Fn<bool(const SharedValue &, const SharedValue &)>>>;
    Comparison equal;
    Node(NodeId identity, rstd::any::TypeId value_type, Comparison comparison, NodeOptions options)
        : id(identity), name(rstd::move(options.name)), type(value_type), equal(rstd::move(comparison)) {}
    template <class Equal>
    Node(NodeId identity, rstd::any::TypeId value_type, Equal comparison, NodeOptions options)
        : Node(identity, value_type, Comparison::make(rstd::move(comparison)), rstd::move(options)) {}
};
struct GraphData {
    struct Slot {
        Version generation { 1 };
        Rc<Node> node;
    };
    rstd::thread::ThreadId thread { rstd::thread::current_id() };
    rstd::rc::Weak<GraphData> self;
    Version id {}, epoch { 1 }, propagation {}, next_order { 1 };
    GraphLimits limits;
    GraphStats stats;
    MemoryVector<Slot> slots;
    MemoryVector<Rc<Observer>> observers, pending;
    Vec<usize> free_slots;
    Vec<NodeId> retiring;
    Vec<StateDiagnostic> diagnostics;
    MemoryVector<NodeId> evaluating;
    unsigned reads {};
    unsigned observations {};
    unsigned write_blocks {};
    bool pending_ordered { true };
    bool notifying {}, publishing {}, cleaning {}, transaction {}, closed {}, closing {};
    explicit GraphData(GraphLimits value);
    auto check() const -> Option<StateError> {
        if (thread != rstd::thread::current_id())
            return Some(StateError::WrongThread);
        if (closed)
            return Some(StateError::Closed);
        return None();
    }
    auto busy() const -> bool {
        return reads || observations || notifying || publishing || cleaning || !evaluating.is_empty();
    }
    auto next_node_id(bool observed) -> Result<NodeId, StateError>;
    auto insert_node(NodeId identity, rstd::any::TypeId type, Node::Comparison comparison, NodeOptions options) -> Rc<Node>;
    auto read_node(const GraphView &graph, NodeId value, rstd::any::TypeId type) -> Result<Rc<Node>, StateError>;
    auto resolve(NodeId value) const -> Rc<Node>;
    auto validate(NodeId value) const -> Option<StateError>;
    void report(StateError error, NodeId value);
    void attach(Rc<Observer> observer);
    void detach(Observer &observer);
    void enqueue(Node &node, InvalidationReason reason);
    void notify();
    void retire(NodeId value);
    void cleanup();
    auto invalidate(NodeId value) -> Result<empty, StateError>;
    auto ensure(NodeId value) -> Result<empty, StateError>;
    auto edge_from(NodeId from, NodeId target) const -> GraphEdge;
    auto follow(const GraphEdge &edge) const -> Rc<Node>;
    auto would_cycle(const Node &node, const GraphEdge &dependency) -> bool;
    auto replace_dependencies(Node &node, Vec<GraphEdge> reads, bool succeeded) -> Option<StateError>;
};
class GraphView {
    rstd::rc::Weak<GraphData> data_;
    Option<rstd::thread::ThreadId> thread_;
    Version id_ {};
    friend class Graph;
    friend class ObservationBatch;
    friend class EvalContext;
    friend class Subscription;
    template <class T>
    friend class Cell;
    template <class T>
    friend class Computed;
    friend auto begin_read(GraphView) -> Result<ReadBatch, StateError>;
    friend auto begin_update(GraphView) -> Result<GraphUpdate, StateError>;
    friend auto protect_writes(GraphView) -> Result<StateWriteGuard, StateError>;
    explicit GraphView(const Rc<GraphData> &data);
    auto open() const -> Result<Rc<GraphData>, StateError>;

  public:
    GraphView() = default;
    auto id() const -> Version { return id_; }
    auto epoch() const -> Result<Version, StateError>;
    // Tests a previously observed version without evaluating a dirty computed value.
    auto matches_version(NodeId value, Version version) const -> bool;
    template <class T, class F>
    auto watch(const Value<T> &value, F callback) const -> Result<Subscription, StateError>;
    template <class F>
    auto watch(NodeId value, F callback) const -> Result<Subscription, StateError>;
};
class StateWriteGuard {
    friend class ObservationBatch;
    Rc<GraphData> data_;
    friend auto protect_writes(GraphView) -> Result<StateWriteGuard, StateError>;
    explicit StateWriteGuard(Rc<GraphData> data) : data_(rstd::move(data)) { ++data_.get()->write_blocks; }

  public:
    StateWriteGuard(const StateWriteGuard &) = delete;
    StateWriteGuard(StateWriteGuard &&) = default;
    ~StateWriteGuard();
};
auto protect_writes(GraphView graph) -> Result<StateWriteGuard, StateError>;
template <class T>
class Value {
    GraphView graph_;
    NodeId id_;
    friend class ReadBatch;
    friend class EvalContext;
    friend class Graph;
    friend class ObservationBatch;
    Value(GraphView graph, NodeId id) : graph_(rstd::move(graph)), id_(id) {}

  public:
    Value() = default;
    auto id() const -> NodeId { return id_; }
    auto graph() const -> GraphView { return graph_; }
    auto dependency() const -> Dependency { return { id_ }; }
};
class EvalContext final : private ReadObserver {
    inline static thread_local EvalContext *active_ {};
    GraphData &graph_;
    Node &node_;
    Option<StateError> fault_;
    Vec<GraphEdge> reads_;
    ReadTracking tracking_ { *this };
    EvalContext *previous_;
    usize remaining_;
    friend struct GraphData;
    template <class T>
    friend auto read(const Value<T> &) -> Result<ValueSnapshot<T>, StateError>;
    EvalContext(GraphData &graph, Node &node)
        : graph_(graph), node_(node), previous_(rstd::exchange(active_, this)), remaining_(graph.limits.evaluation_depth) {
        if (previous_ && previous_->remaining_ < remaining_)
            remaining_ = previous_->remaining_;
        --remaining_;
    }
    ~EvalContext() override { active_ = previous_; }
    auto observed(const GraphView &, const NodeId &id, Version) -> Option<StateError> override {
        fault_ = Some(id.graph == graph_.id ? StateError::Reentrant : StateError::WrongGraph);
        return fault_;
    }
    auto read_node(const GraphView &graph, NodeId id, rstd::any::TypeId type, Version &epoch) -> Result<Rc<Node>, StateError>;

  public:
    auto fault() const -> Option<StateError> { return fault_; }
    template <class T>
    auto read(const Value<T> &value) -> Result<ValueSnapshot<T>, StateError> {
        Version epoch {};
        auto result = read_node(value.graph_, value.id(), rstd::any::TypeId::of<T>(), epoch);
        if (result.is_err()) {
            fault_ = Some(result.unwrap_err());
            return Err(*fault_);
        }
        const auto &node = *result;
        return Ok<ValueSnapshot<T>, StateError>(ValueSnapshot<T>(node->current, node->version, epoch));
    }
};
class ReadBatch {
    Rc<GraphData> data_;
    Version epoch_ {};
    friend auto begin_read(GraphView) -> Result<ReadBatch, StateError>;
    auto read_node(const GraphView &graph, NodeId value, rstd::any::TypeId type) -> Result<Rc<Node>, StateError>;
    explicit ReadBatch(Rc<GraphData> data) : data_(rstd::move(data)), epoch_(data_.get()->epoch) {
        ++data_.get()->reads;
    }

  public:
    ReadBatch() = default;
    ReadBatch(const ReadBatch &) = delete;
    ReadBatch(ReadBatch &&) = default;
    ~ReadBatch();
    void finish();
    auto epoch() const -> Version { return epoch_; }
    template <class T>
    auto read(const Value<T> &value) -> Result<ValueSnapshot<T>, StateError> {
        auto result = read_node(value.graph_, value.id(), rstd::any::TypeId::of<T>());
        if (result.is_err())
            return Err(result.unwrap_err());
        const auto &node = *result;
        return Ok<ValueSnapshot<T>, StateError>(ValueSnapshot<T>(node->current, node->version, epoch_));
    }
};
auto begin_read(GraphView graph) -> Result<ReadBatch, StateError>;
template <class T>
auto read(const Value<T> &value) -> Result<ValueSnapshot<T>, StateError> {
    if (auto context = EvalContext::active_) {
        if (!context->node_.automatic)
            return Err(StateError::Reentrant);
        return context->read(value);
    }
    auto batch = begin_read(value.graph());
    if (batch.is_err())
        return Err(batch.unwrap_err());
    return batch.unwrap().read(value);
}
template <class T, class F>
auto GraphView::watch(const Value<T> &value, F callback) const -> Result<Subscription, StateError> {
    return watch(value.id(), rstd::move(callback));
}
template <class F>
auto GraphView::watch(NodeId value, F callback) const -> Result<Subscription, StateError> {
    auto opened = open();
    if (opened.is_err())
        return Err(opened.unwrap_err());
    auto data = opened.unwrap();
    if (data.get()->busy())
        return Err(StateError::Reentrant);
    if (auto error = data.get()->validate(value); error.is_some())
        return Err(*error);
    if (data.get()->observers.len() >= data.get()->limits.observers)
        return Err(StateError::Capacity);
    auto observer = rstd::rc::make_rc_in<Observer>(memory_allocator(MemoryKind::Composition), value, rstd::move(callback));
    data.get()->attach(observer);
    return Ok(Subscription(rstd::move(observer), data.downgrade()));
}
class GraphUpdate;
template <class T>
class Cell {
    Value<T> value_;
    bool owner_ { true };
    void release() {
        if (owner_) {
            auto data = value_.graph().open();
            if (data.is_ok())
                data.unwrap().get()->retire(value_.id());
            owner_ = false;
        }
    }
    friend class Graph;
    friend class ObservationBatch;
    template <class U>
    friend class Computed;
    template <class K, class V, class Hash, class KeyEqual, class Equal>
    friend class KeyedStore;
    friend class GraphUpdate;
    explicit Cell(Value<T> value) : value_(rstd::move(value)) {}
    auto source_snapshot() const -> Result<ValueSnapshot<T>, StateError> {
        auto opened = value_.graph().open();
        if (opened.is_err())
            return Err(opened.unwrap_err());
        auto data = opened.unwrap();
        auto node = data->resolve(value_.id());
        if (!owner_ || !node)
            return Err(StateError::SourceGone);
        return Ok<ValueSnapshot<T>, StateError>(ValueSnapshot<T>(node->current, node->version, data->epoch));
    }

  public:
    Cell(const Cell &) = delete;
    Cell(Cell &&other) : value_(other.value_), owner_(rstd::exchange(other.owner_, false)) {}
    auto operator=(Cell &&other) -> Cell & {
        if (this != &other) {
            release();
            value_ = other.value_;
            owner_ = rstd::exchange(other.owner_, false);
        }
        return *this;
    }
    ~Cell() { release(); }
    auto value() const -> Value<T> { return value_; }
    auto owns() const -> bool { return owner_; }
    auto set(T value) -> Result<empty, StateError>;
};
template <class T>
class Computed {
    Cell<T> owner_;
    friend class Graph;
    explicit Computed(Value<T> value) : owner_(rstd::move(value)) {}

  public:
    Computed(const Computed &) = delete;
    Computed(Computed &&) = default;
    auto operator=(Computed &&) -> Computed & = default;
    auto value() const -> Value<T> { return owner_.value(); }
    auto invalidate() -> Result<empty, StateError> {
        if (ReadTracking::current())
            return Err(StateError::Reentrant);
        auto opened = value().graph().open();
        if (opened.is_err())
            return Err(opened.unwrap_err());
        auto data = opened.unwrap();
        if (data.get()->busy() || data.get()->transaction || data.get()->write_blocks)
            return Err(StateError::Reentrant);
        return data.get()->invalidate(value().id());
    }
};
struct CommitResult {
    Version epoch;
    usize changed;
};
class GraphUpdate {
    struct Write {
        NodeId id;
        SharedValue value;
        bool observation {};
    };
    Rc<GraphData> data_;
    Vec<Write> writes_;
    friend auto begin_update(GraphView) -> Result<GraphUpdate, StateError>;
    template <class K, class V, class Hash, class KeyEqual, class Equal>
    friend class KeyedStore;
    explicit GraphUpdate(Rc<GraphData> data);

    auto writable(NodeId value, bool owns) const -> Result<NodeId, StateError>;
    template <class T>
    auto writable(const Cell<T> &cell) const -> Result<NodeId, StateError> {
        return writable(cell.value_.id(), cell.owns());
    }
    void put(Write prepared);
    void put_all(Vec<Write> prepared);

  public:
    GraphUpdate(const GraphUpdate &) = delete;
    GraphUpdate(GraphUpdate &&) = default;
    ~GraphUpdate();
    template <class T>
    auto set(const Cell<T> &cell, T value) -> Result<empty, StateError> {
        auto id = writable(cell);
        if (id.is_err())
            return Err(id.unwrap_err());
        put({ id.unwrap(), store(rstd::move(value)) });
        return Ok(empty {});
    }
    template <class T>
    auto read(const Cell<T> &cell) -> Result<ValueSnapshot<T>, StateError> {
        if (!data_)
            return Err(StateError::Closed);
        if (auto error = data_.get()->check(); error.is_some())
            return Err(*error);
        if (auto error = data_.get()->validate(cell.value().id()); error.is_some())
            return Err(*error);
        auto node = data_.get()->resolve(cell.value().id());
        for (auto &write : writes_)
            if (write.id == node.get()->id)
                return Ok<ValueSnapshot<T>, StateError>(ValueSnapshot<T>(write.value, node.get()->version, data_.get()->epoch));
        return Ok<ValueSnapshot<T>, StateError>(ValueSnapshot<T>(node.get()->current, node.get()->version, data_.get()->epoch));
    }
    auto commit() -> Result<CommitResult, StateError>;
};
auto begin_update(GraphView graph) -> Result<GraphUpdate, StateError>;
template <class T>
auto Cell<T>::set(T value) -> Result<empty, StateError> {
    auto started = begin_update(value_.graph());
    if (started.is_err())
        return Err(started.unwrap_err());
    auto update = started.unwrap();
    auto written = update.set(*this, rstd::move(value));
    if (written.is_err())
        return written;
    auto committed = update.commit();
    return committed.is_err() ? Result<empty, StateError>(Err(committed.unwrap_err()))
                              : Result<empty, StateError>(Ok(empty {}));
}
struct ValueEqual {
    template <class T>
    auto operator()(const T &a, const T &b) const -> bool {
        if constexpr (requires { a.as_str(); })
            return a.as_str() == b.as_str();
        else
            return a == b;
    }
};
template <class T, class Equal>
auto allocate_node(Rc<GraphData> &data, Equal comparison, NodeOptions options, bool observed = false)
    -> Result<Rc<Node>, StateError> {
    auto identity = data.get()->next_node_id(observed);
    if (identity.is_err())
        return Err(identity.unwrap_err());
    auto equal = Node::Comparison::make([comparison = rstd::move(comparison)](const SharedValue &a, const SharedValue &b) {
        return comparison(*rstd::any::downcast_ref<T>(a.deref()).unwrap(),
                          *rstd::any::downcast_ref<T>(b.deref()).unwrap());
    });
    return Ok<Rc<Node>, StateError>(data.get()->insert_node(*identity, rstd::any::TypeId::of<T>(), rstd::move(equal), rstd::move(options)));
}
class ObservationBatch {
    Rc<GraphData> data_;
    Version epoch_ {};
    Vec<NodeId> cells_;
    Vec<Rc<Observer>> observers_;
    bool reading_ {}, published_ {};
    explicit ObservationBatch(Rc<GraphData> data);

    static auto begin_impl(GraphView graph, const StateWriteGuard *protection) -> Result<ObservationBatch, StateError>;

  public:
    static auto begin(GraphView graph) -> Result<ObservationBatch, StateError> { return begin_impl(graph, nullptr); }
    static auto begin_protected(GraphView graph, const StateWriteGuard &protection)
        -> Result<ObservationBatch, StateError> {
        return begin_impl(graph, &protection);
    }
    ObservationBatch(const ObservationBatch &) = delete;
    ObservationBatch(ObservationBatch &&other);
    ~ObservationBatch();
    auto graph() const -> Version { return data_.get()->id; }
    auto ready() const -> Result<empty, StateError>;
    // Unlike GraphView::matches_version, refreshes pending computed dependencies.
    auto validate_version(NodeId value, Version version) -> Result<bool, StateError>;
    void finish_reads();
    void publish();
    template <class T, class Equal = ValueEqual>
    auto cell(T initial, Equal equal = {}) -> Result<Cell<T>, StateError> {
        if (!reading_)
            return Err(StateError::Reentrant);
        auto available = ready();
        if (available.is_err())
            return Err(available.unwrap_err());
        auto allocated = allocate_node<T>(data_, rstd::move(equal), {}, true);
        if (allocated.is_err())
            return Err(allocated.unwrap_err());
        auto node = allocated.unwrap();
        node.get()->source = node.get()->evaluated = true;
        node.get()->current = store(rstd::move(initial));
        cells_.push(NodeId(node.get()->id));
        return Ok<Cell<T>, StateError>(Cell<T>(Value<T>(GraphView(data_), node.get()->id)));
    }
    template <class T>
    auto read(const Value<T> &value) -> Result<ValueSnapshot<T>, StateError> {
        if (!reading_)
            return Err(StateError::Reentrant);
        auto available = ready();
        if (available.is_err())
            return Err(available.unwrap_err());
        auto result = data_.get()->read_node(value.graph_, value.id(), rstd::any::TypeId::of<T>());
        if (result.is_err())
            return Err(result.unwrap_err());
        const auto &node = *result;
        return Ok<ValueSnapshot<T>, StateError>(ValueSnapshot<T>(node->current, node->version, epoch_));
    }
    template <class F>
    auto watch(NodeId id, F &&callback) -> Result<Subscription, StateError> {
        if (!reading_ || published_)
            return Err(StateError::Reentrant);
        auto available = ready();
        if (available.is_err())
            return Err(available.unwrap_err());
        if (auto error = data_.get()->validate(id); error.is_some())
            return Err(*error);
        if (data_.get()->observers.len() + observers_.len() >= data_.get()->limits.observers)
            return Err(StateError::Capacity);
        auto observer = rstd::rc::make_rc_in<Observer>(memory_allocator(MemoryKind::Composition), id, rstd::forward<F>(callback));
        observers_.push(observer.clone());
        data_.get()->observers.reserve(observers_.len());
        auto node = data_.get()->resolve(id);
        node.get()->watchers.reserve(++node.get()->reserved_watchers);
        return Ok(Subscription(rstd::move(observer), data_.downgrade()));
    }
    template <class T, class F>
    auto watch(const Value<T> &value, F callback) -> Result<Subscription, StateError> {
        return watch(value.id(), rstd::move(callback));
    }
};
class Graph {
    Rc<GraphData> data_;

  public:
    explicit Graph(GraphLimits limits = {});
    Graph(const Graph &) = delete;
    ~Graph();
    auto view() const -> GraphView { return GraphView(data_); }
    auto epoch() const -> Version { return data_.get()->epoch; }
    auto stats() const -> GraphStats { return data_.get()->stats; }
    auto take_diagnostics() -> Vec<StateDiagnostic> { return rstd::exchange(data_.get()->diagnostics, {}); }
    template <class T, class Equal = ValueEqual>
    auto cell(T initial, Equal equal = {}, NodeOptions options = {}) -> Result<Cell<T>, StateError> {
        auto allocated = allocate_node<T>(data_, rstd::move(equal), rstd::move(options));
        if (allocated.is_err())
            return Err(allocated.unwrap_err());
        auto node = allocated.unwrap();
        node.get()->source = node.get()->evaluated = true;
        node.get()->current = store(rstd::move(initial));
        return Ok<Cell<T>, StateError>(Cell<T>(Value<T>(view(), node.get()->id)));
    }
    template <class T, class F, class Equal = ValueEqual>
    auto computed(Dependencies dependencies, F evaluate, Equal equal = {}, NodeOptions options = {})
        -> Result<Computed<T>, StateError> {
        if (auto error = data_.get()->check(); error.is_some())
            return Err(*error);
        Vec<GraphEdge> keys;
        for (auto &dependency : dependencies.values()) {
            if (auto error = data_.get()->validate(dependency.id); error.is_some())
                return Err(*error);
            bool present = false;
            for (const auto &key : keys)
                present |= key.id == dependency.id;
            if (!present)
                keys.push({ dependency.id, {} });
        }
        if (data_.get()->stats.edges + keys.len() > data_.get()->limits.edges)
            return Err(StateError::Capacity);
        auto allocated = allocate_node<T>(data_, rstd::move(equal), rstd::move(options));
        if (allocated.is_err())
            return Err(allocated.unwrap_err());
        auto node = allocated.unwrap();
        node.get()->dirty = true;
        node.get()->automatic = dependencies.is_automatic();
        node.get()->dependencies = rstd::move(keys);
        for (const auto &key : node.get()->dependencies)
            data_.get()->resolve(key.id).get()->consumers.push({ node.get()->id, {} });
        data_.get()->stats.edges += node.get()->dependencies.len();
        node.get()->evaluate = Some(Box<rstd::dyn<rstd::FnMut<Result<SharedValue, StateError>(EvalContext &)>>>::make(
            [evaluate = rstd::move(evaluate)](EvalContext &context) mutable -> Result<SharedValue, StateError> {
                auto result = [&]() -> Result<T, StateError> {
                    if constexpr (requires { evaluate(context); })
                        return evaluate(context);
                    else
                        return evaluate();
                }();
                if (result.is_err())
                    return Err(result.unwrap_err());
                return Ok(store<T>(rstd::move(result.unwrap())));
            }));
        return Ok<Computed<T>, StateError>(Computed<T>(Value<T>(view(), node.get()->id)));
    }
    template <class T, class F, class Equal = ValueEqual>
        requires requires(F &f, EvalContext &ctx) { f(ctx); } || requires(F &f) { f(); }
    auto computed(F evaluate, Equal equal = {}, NodeOptions options = {}) -> Result<Computed<T>, StateError> {
        return computed<T>(Dependencies::automatic(), rstd::move(evaluate), rstd::move(equal), rstd::move(options));
    }
    auto begin_update() -> Result<GraphUpdate, StateError>;
    auto begin_read() -> Result<ReadBatch, StateError>;
    template <class T>
    auto read(const Value<T> &value) -> Result<ValueSnapshot<T>, StateError> {
        auto batch = begin_read();
        if (batch.is_err())
            return Err(batch.unwrap_err());
        return batch.unwrap().read(value);
    }
    template <class T, class F>
    auto watch(const Value<T> &value, F callback) -> Result<Subscription, StateError> {
        if (auto error = data_.get()->check(); error.is_some())
            return Err(*error);
        return view().watch(value, rstd::move(callback));
    }
    auto close() -> Result<empty, StateError>;
};
} // namespace vui::state

export extern template class vui::state::Cell<bool>;
export extern template class vui::state::ValueSnapshot<bool>;
