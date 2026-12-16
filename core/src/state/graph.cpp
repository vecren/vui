module vui;
import :memory;
import :state.tracking;
import :state.graph;
import ligraph;
import rstd;

using namespace rstd::prelude;
using rstd::rc::Rc;

namespace vui::state {

Subscription::Subscription(Rc<Observer> observer, rstd::rc::Weak<GraphData> graph)
    : observer_(rstd::move(observer)), graph_(rstd::move(graph)) {}

auto Subscription::operator=(Subscription &&other) -> Subscription & {
    if (this != &other) {
        disconnect();
        observer_ = rstd::move(other.observer_);
        graph_ = rstd::move(other.graph_);
    }
    return *this;
}

Subscription::~Subscription() { disconnect(); }

GraphData::GraphData(GraphLimits value) : limits(value),
                                          slots(memory_allocator(MemoryKind::Composition)),
                                          observers(memory_allocator(MemoryKind::Composition)),
                                          evaluating(memory_allocator(MemoryKind::Composition)) {
    static rstd::sync::atomic::Atomic<rstd::u64> sequence { rstd::u64(1) };
    id = sequence.fetch_add(rstd::u64(1), rstd::sync::atomic::Ordering::Relaxed).to_primitive();
}

auto GraphData::next_node_id(bool observed) -> Result<NodeId, StateError> {
    if (!observed && ReadTracking::current())
        return Err(StateError::Reentrant);
    if (auto error = check(); error.is_some())
        return Err(*error);
    if ((!observed && (busy() || write_blocks)) || transaction)
        return Err(StateError::Reentrant);
    if (stats.nodes >= limits.nodes)
        return Err(StateError::Capacity);
    usize slot {};
    while (slot < slots.len() && slots[slot].node)
        ++slot;
    if (slot == slots.len())
        slots.push({});
    return Ok(NodeId { id, slots[slot].generation, slot });
}

auto GraphData::insert_node(NodeId identity, rstd::any::TypeId type, Node::Comparison comparison, NodeOptions options) -> Rc<Node> {
    auto node = rstd::rc::make_rc_in<Node>(memory_allocator(MemoryKind::Composition), identity, type, rstd::move(comparison), rstd::move(options));
    slots[identity.slot].node = node;
    ++stats.nodes;
    return node;
}

auto GraphData::resolve(NodeId value) const -> Rc<Node> {
    if (value.graph != id || value.slot >= slots.len())
        return {};
    const auto &slot = slots[value.slot];
    return slot.generation == value.generation ? slot.node : Rc<Node> {};
}

auto GraphData::validate(NodeId value) const -> Option<StateError> {
    if (value.graph != id)
        return Some(StateError::WrongGraph);
    if (!resolve(value))
        return Some(StateError::SourceGone);
    return None();
}

void GraphData::report(StateError error, NodeId value) {
    auto node = resolve(value);
    StateDiagnostic diagnostic { error, value, {}, node ? String::make(node->name.as_str()) : String {} };
    for (auto dependency : evaluating)
        diagnostic.path.push(NodeId(dependency));
    if (diagnostics.len() == usize(256))
        diagnostics.remove(usize());
    diagnostics.push(rstd::move(diagnostic));
}

void GraphData::dirty(NodeId value, InvalidationReason reason) {
    ++propagation;
    auto view = ligraph::traversal_view<NodeId, StateError>(
        [](NodeId) -> Result<empty, StateError> {
            return Ok(empty {});
        },
        [this](NodeId id) {
            auto neighbors = rstd::iter::from_fn([node = resolve(id), index = usize()]() mutable -> Option<NodeId> {
                if (!node || index == node->consumers.len())
                    return None();
                return Some(NodeId(node->consumers[index++]));
            });
            return Result<decltype(neighbors), StateError>(Ok(rstd::move(neighbors)));
        });
    Vec<NodeId> roots;
    roots.push(NodeId(value));
    auto pending = ligraph::bfs(rstd::move(view), roots.as_slice(), [this](NodeId id) {
                       auto node = resolve(id);
                       if (!node)
                           return true;
                       if (node->marked == propagation)
                           return false;
                       node.get()->marked = propagation;
                       return true;
                   }).unwrap();
    while (auto next = pending.next()) {
        auto key = rstd::move(*next).unwrap();
        auto node = resolve(key);
        for (auto &observer : observers)
            if (observer.get()->active && observer.get()->value == key) {
                observer.get()->pending = true;
                observer.get()->reason = reason;
            }
        if (!node)
            continue;
        node.get()->dirty = true;
        ++stats.invalidations;
    }
}

void GraphData::notify() {
    if (busy())
        return;
    notifying = true;
    MemoryVector<Rc<Observer>> batch { memory_allocator(MemoryKind::Composition) };
    for (auto &observer : observers)
        if (observer.get()->active && observer.get()->pending)
            batch.push(observer.clone());
    for (auto &observer : batch) {
        if (!observer.get()->active || !observer.get()->pending)
            continue;
        observer.get()->pending = false;
        ++stats.notifications;
        observer.get()->schedule->operator()({ observer.get()->value, epoch, observer.get()->reason });
    }
    observers.retain([](const auto &observer) {
        return observer.get()->active;
    });
    stats.observers = observers.len();
    notifying = false;
    cleanup();
}

void GraphData::retire(NodeId value) {
    auto node = resolve(value);
    if (!node || closed)
        return;
    node.get()->retire = true;
    if (!busy())
        cleanup();
}

void GraphData::prune_observers() {
    if (busy() || closed)
        return;
    cleaning = true;
    bool remaining;
    do {
        observers.retain([](const auto &observer) {
            return observer->active;
        });
        remaining = false;
        for (auto &observer : observers)
            remaining |= !observer->active;
    } while (remaining);
    stats.observers = observers.len();
    cleaning = false;
    cleanup();
}

void GraphData::cleanup() {
    if (busy())
        return;
    cleaning = true;
    bool changed = false;
    for (auto &slot : slots) {
        if (!slot.node || !slot.node.get()->retire)
            continue;
        auto node = slot.node;
        dirty(node.get()->id, InvalidationReason::SourceGone);
        for (auto id : node.get()->dependencies) {
            auto dependency = resolve(id);
            if (dependency)
                dependency.get()->consumers.retain([&](NodeId consumer) {
                    return consumer != node.get()->id;
                });
        }
        stats.edges -= node.get()->dependencies.len();
        --stats.nodes;
        slot.node = {};
        ++slot.generation;
        changed = true;
    }
    cleaning = false;
    if (changed) {
        ++epoch;
        notify();
    }
    if (closing) {
        closing = false;
        closed = true;
        ++epoch;
        notifying = true;
        for (auto &observer : observers)
            if (observer.get()->active) {
                observer.get()->schedule->operator()({ observer.get()->value, epoch, InvalidationReason::Closed });
                observer.get()->active = false;
            }
        notifying = false;
        observers.clear();
        slots.clear();
        stats.nodes = stats.edges = stats.observers = usize();
    }
}

void Subscription::disconnect() {
    if (!observer_)
        return;
    observer_.get()->active = false;
    auto graph = graph_.upgrade();
    if (graph.is_some())
        graph->get()->prune_observers();
    observer_ = {};
}

GraphView::GraphView(const Rc<GraphData> &data)
    : data_(data.downgrade()), thread_(Some(rstd::thread::ThreadId(data.get()->thread))), id_(data.get()->id) {}

auto GraphView::open() const -> Result<Rc<GraphData>, StateError> {
    if (thread_.is_some() && *thread_ != rstd::thread::current_id())
        return Err(StateError::WrongThread);
    auto data = data_.upgrade();
    if (data.is_none() || (*data).get()->closed)
        return Err(StateError::Closed);
    return Ok(rstd::move(*data));
}

auto GraphView::epoch() const -> Result<Version, StateError> {
    auto data = open();
    if (data.is_err())
        return Err(data.unwrap_err());
    return Ok(data.unwrap()->epoch);
}

auto GraphView::matches_version(NodeId value, Version version) const -> bool {
    auto data = open();
    if (data.is_err())
        return false;
    auto node = (*data)->resolve(value);
    return node && node->evaluated && (node->source || !node->dirty) && node->version == version;
}

StateWriteGuard::~StateWriteGuard() {
    if (data_)
        --data_.get()->write_blocks;
}

auto protect_writes(GraphView graph) -> Result<StateWriteGuard, StateError> {
    auto data = graph.open();
    if (data.is_err())
        return Err(data.unwrap_err());
    return Ok(StateWriteGuard(data.unwrap()));
}

static auto contains_id(const Vec<NodeId> &values, NodeId id) -> bool {
    for (auto key : values)
        if (key == id)
            return true;
    return false;
}

auto GraphData::would_cycle(const Node &node, const Node &dependency) -> bool {
    if (dependency.source || node.consumers.is_empty())
        return false;
    ++propagation;
    Vec<NodeId> work;
    work.push(NodeId(dependency.id));
    while (auto id = work.pop()) {
        if (*id == node.id)
            return true;
        auto upstream = resolve(*id);
        if (!upstream || upstream->source || upstream->marked == propagation)
            continue;
        upstream.get()->marked = propagation;
        for (auto edge : upstream->dependencies)
            work.push(NodeId(edge));
    }
    return false;
}

auto EvalContext::read_node(NodeId id, rstd::any::TypeId type) -> Result<Rc<Node>, StateError> {
    if (active_ != this || ReadTracking::current() != this)
        return Err(StateError::Reentrant);
    if (id.graph != graph_.id)
        return Err(StateError::WrongGraph);
    if (!node_.automatic && !contains_id(node_.dependencies, id))
        return Err(StateError::UndeclaredDependency);
    auto ensured = graph_.ensure(id);
    auto dependency = graph_.resolve(id);
    if (!dependency)
        return Err(StateError::SourceGone);
    if (dependency->type != type)
        return Err(StateError::TypeMismatch);
    if (node_.automatic && !contains_id(reads_, id)) {
        // A failed upstream may still be needed for recovery, but never install a back edge.
        if (ensured.is_err())
            for (auto active : graph_.evaluating)
                if (active == id)
                    return Err(StateError::Cycle);
        if (!contains_id(node_.dependencies, id) && graph_.would_cycle(node_, *dependency))
            return Err(StateError::Cycle);
        reads_.push(NodeId(id));
    }
    if (ensured.is_err())
        return Err(ensured.unwrap_err());
    return Ok(rstd::move(dependency));
}

auto GraphData::replace_dependencies(Node &node, Vec<NodeId> reads, bool succeeded) -> Option<StateError> {
    auto committed = reads.len();
    if (!succeeded) {
        Vec<NodeId> recovery;
        for (usize i {}; i < node.committed_dependencies; ++i)
            if (resolve(node.dependencies[i]))
                recovery.push(NodeId(node.dependencies[i]));
        committed = recovery.len();
        for (auto id : reads)
            if (!contains_id(recovery, id))
                recovery.push(NodeId(id));
        reads = rstd::move(recovery);
    }
    const auto other_edges = stats.edges - node.dependencies.len();
    if (reads.len() > limits.edges - other_edges)
        return Some(StateError::Capacity);
    for (auto id : node.dependencies)
        if (!contains_id(reads, id))
            if (auto upstream = resolve(id))
                upstream.get()->consumers.retain([&](NodeId other) {
                    return other != node.id;
                });
    for (auto id : reads)
        if (!contains_id(node.dependencies, id))
            resolve(id).get()->consumers.push(NodeId(node.id));
    node.dependencies = rstd::move(reads);
    node.committed_dependencies = committed;
    stats.edges = other_edges + node.dependencies.len();
    return None();
}

auto GraphData::ensure(NodeId value) -> Result<empty, StateError> {
    struct StackGuard {
        MemoryVector<NodeId> &stack;
        usize size;
        ~StackGuard() {
            while (stack.len() > size)
                stack.pop();
        }
    } guard { evaluating, evaluating.len() };
    if (auto error = validate(value); error.is_some())
        return Err(*error);
    auto target = resolve(value);
    if (target.get()->source)
        return Ok(empty {});
    for (auto active : evaluating)
        if (active == value) {
            report(StateError::Cycle, value);
            return Err(StateError::Cycle);
        }
    if (!target.get()->dirty && target.get()->evaluated) {
        ++stats.cache_hits;
        return target.get()->error.is_some() ? Result<empty, StateError>(Err(*target.get()->error))
                                             : Result<empty, StateError>(Ok(empty {}));
    }
    if (evaluation_depth >= limits.evaluation_depth)
        return Err(StateError::Capacity);
    struct Work {
        NodeId id;
        bool ready;
    };
    Vec<Work> work;
    work.push({ value, false });
    while (!work.is_empty()) {
        auto item = work.pop().unwrap();
        auto node = resolve(item.id);
        if (!node || node.get()->source || (!node.get()->dirty && node.get()->evaluated))
            continue;
        if (!item.ready) {
            for (auto active : evaluating)
                if (active == item.id) {
                    report(StateError::Cycle, item.id);
                    return Err(StateError::Cycle);
                }
            evaluating.push(NodeId(item.id));
            work.push({ item.id, true });
            // An obsolete dynamic branch could now be invalid or cyclic.
            if (node->automatic)
                continue;
            for (auto dependency : node.get()->dependencies) {
                auto upstream = resolve(dependency);
                if (upstream && !upstream.get()->source && (upstream.get()->dirty || !upstream.get()->evaluated))
                    work.push({ dependency, false });
            }
            continue;
        }
        evaluating.pop();
        Vec<Version> versions;
        Option<StateError> error;
        bool changed = node->force || !node->evaluated || node->dependencies.len() != node->versions.len();
        for (auto dependency : node.get()->dependencies) {
            auto upstream = resolve(dependency);
            if (!upstream) {
                versions.push(Version {});
                if (node->automatic)
                    changed = true;
                else
                    error = Some(StateError::SourceGone);
            } else {
                versions.push(Version(upstream.get()->version));
                if (node->automatic)
                    changed |= !upstream->source && upstream->dirty;
                else if (upstream.get()->error.is_some())
                    error = upstream.get()->error;
            }
        }
        for (usize i {}; !changed && i < versions.len(); ++i)
            changed = versions[i] != node.get()->versions[i];
        if (!changed) {
            node.get()->dirty = false;
            ++stats.cache_hits;
            continue;
        }
        SharedValue next;
        evaluating.push(NodeId(node.get()->id));
        if (error.is_none()) {
            EvalContext context(*this, *node.get());
            ++stats.evaluations;
            auto result = (*node.get()->evaluate)->operator()(context);
            if (context.fault().is_some())
                error = context.fault();
            else if (result.is_err())
                error = Some(result.unwrap_err());
            else
                next = result.unwrap();
            if (node->automatic) {
                if (auto failure = replace_dependencies(*node.get(), rstd::move(context.reads_), error.is_none()))
                    error = failure;
                versions.clear();
                for (auto id : node->dependencies) {
                    auto upstream = resolve(id);
                    versions.push(upstream ? Version(upstream->version) : Version {});
                }
            }
        }
        bool different =
            node.get()->evaluated &&
            (error != node.get()->error ||
             (error.is_none() && (!node.get()->current || !node.get()->equal->operator()(node.get()->current, next))));
        if (different)
            ++node.get()->version;
        if (error.is_some() && (!node.get()->evaluated || error != node.get()->error))
            report(*error, node.get()->id);
        evaluating.pop();
        if (error.is_none())
            node.get()->current = rstd::move(next);
        node.get()->error = error;
        node.get()->versions = rstd::move(versions);
        node.get()->dirty = node.get()->force = false;
        node.get()->evaluated = true;
    }
    return target.get()->error.is_some() ? Result<empty, StateError>(Err(*target.get()->error))
                                         : Result<empty, StateError>(Ok(empty {}));
}

auto GraphData::read_node(const GraphView &graph, NodeId value, rstd::any::TypeId type) -> Result<Rc<Node>, StateError> {
    auto result = ensure(value);
    auto node = resolve(value);
    if (result.is_err()) {
        const auto error = result.unwrap_err();
        if (auto observer = ReadTracking::current(); observer && node && node->type == type)
            observer->failed(graph, value, node->version, error);
        return Err(error);
    }
    if (node->type != type)
        return Err(StateError::TypeMismatch);
    if (auto observer = ReadTracking::current())
        if (auto error = observer->observed(graph, value, node->version); error.is_some())
            return Err(*error);
    return Ok<Rc<Node>, StateError>(rstd::move(node));
}

auto ReadBatch::read_node(const GraphView &graph, NodeId value, rstd::any::TypeId type) -> Result<Rc<Node>, StateError> {
    if (!data_)
        return Err(StateError::Closed);
    if (auto error = data_.get()->check(); error.is_some())
        return Err(*error);
    if (!data_.get()->evaluating.is_empty())
        return Err(StateError::Reentrant);
    return data_.get()->read_node(graph, value, type);
}

ReadBatch::~ReadBatch() { finish(); }

void ReadBatch::finish() {
    if (data_) {
        auto data = rstd::exchange(data_, {});
        --data.get()->reads;
        data.get()->cleanup();
    }
}

auto begin_read(GraphView graph) -> Result<ReadBatch, StateError> {
    auto opened = graph.open();
    if (opened.is_err())
        return Err(opened.unwrap_err());
    auto data = opened.unwrap();
    if (data.get()->notifying || data.get()->publishing || !data.get()->evaluating.is_empty() || data.get()->reads ||
        data.get()->observations)
        return Err(StateError::Reentrant);
    return Ok(ReadBatch(rstd::move(data)));
}

GraphUpdate::GraphUpdate(Rc<GraphData> data) : data_(rstd::move(data)) { data_.get()->transaction = true; }

auto GraphUpdate::writable(NodeId value, bool owns) const -> Result<NodeId, StateError> {
    if (ReadTracking::current())
        return Err(StateError::Reentrant);
    if (!data_)
        return Err(StateError::Closed);
    if (auto error = data_.get()->check(); error.is_some())
        return Err(*error);
    if (data_.get()->busy() || data_.get()->write_blocks)
        return Err(StateError::Reentrant);
    if (!owns)
        return Err(StateError::SourceGone);
    if (auto error = data_.get()->validate(value); error.is_some())
        return Err(*error);
    auto node = data_.get()->resolve(value);
    if (!node.get()->source)
        return Err(StateError::TypeMismatch);
    return Ok(node.get()->id);
}

void GraphUpdate::put(Write prepared) {
    for (auto &write : writes_)
        if (write.id == prepared.id) {
            write.value = rstd::move(prepared.value);
            write.observation &= prepared.observation;
            return;
        }
    writes_.push(rstd::move(prepared));
}

void GraphUpdate::put_all(Vec<Write> prepared) {
    writes_.reserve(prepared.len());
    for (auto &write : prepared)
        put(rstd::move(write));
}

GraphUpdate::~GraphUpdate() {
    if (data_)
        data_.get()->transaction = false;
}

auto GraphUpdate::commit() -> Result<CommitResult, StateError> {
    if (ReadTracking::current())
        return Err(StateError::Reentrant);
    if (!data_)
        return Err(StateError::Closed);
    auto data = data_;
    if (auto error = data.get()->check(); error.is_some())
        return Err(*error);
    if (data.get()->busy() || data.get()->write_blocks)
        return Err(StateError::Reentrant);
    for (auto &write : writes_)
        if (auto error = data.get()->validate(write.id);
            error && !(write.observation && *error == StateError::SourceGone)) {
            data.get()->transaction = false;
            data_ = {};
            return Err(*error);
        }
    data.get()->publishing = true;
    Vec<Write> changed;
    for (auto &write : writes_) {
        auto node = data.get()->resolve(write.id);
        if (write.observation && (!node || node->retire))
            continue;
        if (!node.get()->equal->operator()(node.get()->current, write.value))
            changed.push(rstd::move(write));
    }
    if (!changed.is_empty()) {
        ++data.get()->epoch;
        ++data.get()->stats.commits;
        for (auto &write : changed) {
            auto node = data.get()->resolve(write.id);
            node.get()->current = rstd::move(write.value);
            ++node.get()->version;
        }
        for (auto &write : changed) {
            auto node = data.get()->resolve(write.id);
            node.get()->dirty = false;
            data.get()->dirty(write.id);
            node.get()->dirty = false;
        }
    }
    data.get()->publishing = false;
    data.get()->transaction = false;
    data_ = {};
    data.get()->notify();
    return Ok(CommitResult { data.get()->epoch, changed.len() });
}

auto begin_update(GraphView graph) -> Result<GraphUpdate, StateError> {
    if (ReadTracking::current())
        return Err(StateError::Reentrant);
    auto opened = graph.open();
    if (opened.is_err())
        return Err(opened.unwrap_err());
    auto data = opened.unwrap();
    if (data.get()->busy() || data.get()->transaction || data.get()->write_blocks)
        return Err(StateError::Reentrant);
    return Ok(GraphUpdate(rstd::move(data)));
}

ObservationBatch::ObservationBatch(Rc<GraphData> data)
    : data_(rstd::move(data)), epoch_(data_.get()->epoch), reading_(true) {
    ++data_.get()->reads;
    ++data_.get()->write_blocks;
    ++data_.get()->observations;
}

auto ObservationBatch::begin_impl(GraphView graph, const StateWriteGuard *protection) -> Result<ObservationBatch, StateError> {
    auto opened = graph.open();
    if (opened.is_err())
        return Err(opened.unwrap_err());
    auto data = opened.unwrap();
    const auto protected_here = protection && protection->data_.get() == data.get();
    if (data.get()->busy() || data.get()->transaction || data.get()->write_blocks != unsigned(protected_here))
        return Err(StateError::Reentrant);
    data.get()->prune_observers();
    if (auto error = data.get()->check(); error.is_some())
        return Err(*error);
    return Ok(ObservationBatch(rstd::move(data)));
}

ObservationBatch::ObservationBatch(ObservationBatch &&other)
    : data_(rstd::move(other.data_)), epoch_(other.epoch_), cells_(rstd::move(other.cells_)),
      observers_(rstd::move(other.observers_)), reading_(rstd::exchange(other.reading_, false)),
      published_(other.published_) {}

ObservationBatch::~ObservationBatch() {
    if (!data_)
        return;
    if (!published_) {
        for (auto &observer : observers_)
            observer.get()->active = false;
        for (auto id : cells_)
            if (auto node = data_.get()->resolve(id))
                node.get()->retire = true;
    }
    finish_reads();
    --data_.get()->observations;
    --data_.get()->write_blocks;
    data_.get()->prune_observers();
}

auto ObservationBatch::ready() const -> Result<empty, StateError> {
    if (auto error = data_.get()->check(); error.is_some())
        return Err(*error);
    if (data_.get()->closing)
        return Err(StateError::Closed);
    if (data_.get()->epoch != epoch_)
        return Err(StateError::Reentrant);
    return Ok(empty {});
}

void ObservationBatch::finish_reads() {
    if (reading_) {
        --data_.get()->reads;
        reading_ = false;
    }
}

void ObservationBatch::publish() {
    if (published_)
        return;
    finish_reads();
    for (auto &observer : observers_)
        if (observer.get()->active)
            data_.get()->observers.push(observer.clone());
    data_.get()->stats.observers = data_.get()->observers.len();
    published_ = true;
}

Graph::Graph(GraphLimits limits)
    : data_(rstd::rc::make_rc_in<GraphData>(memory_allocator(MemoryKind::Composition), limits)) {}

Graph::~Graph() {
    if (!data_.get()->closed) {
        data_.get()->closing = true;
        data_.get()->cleanup();
    }
}

auto Graph::begin_update() -> Result<GraphUpdate, StateError> {
    if (auto error = data_.get()->check(); error.is_some())
        return Err(*error);
    return state::begin_update(view());
}

auto Graph::begin_read() -> Result<ReadBatch, StateError> {
    if (auto error = data_.get()->check(); error.is_some())
        return Err(*error);
    return state::begin_read(view());
}

auto Graph::close() -> Result<empty, StateError> {
    if (ReadTracking::current())
        return Err(StateError::Reentrant);
    if (data_.get()->closed)
        return Ok(empty {});
    if (auto error = data_.get()->check(); error.is_some())
        return Err(*error);
    if (data_.get()->busy())
        return Err(StateError::Reentrant);
    data_.get()->closing = true;
    data_.get()->cleanup();
    return Ok(empty {});
}

} // namespace vui::state

template class vui::state::Cell<bool>;
template class vui::state::ValueSnapshot<bool>;
