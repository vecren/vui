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
                                          pending(memory_allocator(MemoryKind::Composition)),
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
    const auto slot = free_slots.pop().unwrap_or(slots.len());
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

void GraphData::attach(Rc<Observer> observer) {
    auto node = resolve(observer->value);
    auto &entry = *observer.get();
    entry.computed = !node->source;
    entry.order = next_order++;
    entry.node_index = node->watchers.len();
    entry.registry_index = observers.len();
    node.get()->watchers.push(observer.clone());
    observers.push(rstd::move(observer));
    stats.observers = observers.len();
}

void GraphData::detach(Observer &observer) {
    if (!observer.order || closed)
        return;
    if (auto node = resolve(observer.value)) {
        auto &watchers = node.get()->watchers;
        auto last = watchers.pop().unwrap();
        if (observer.node_index < watchers.len()) {
            last.get()->node_index = observer.node_index;
            watchers[observer.node_index] = rstd::move(last);
        }
    }
    auto last = observers.pop().unwrap();
    if (observer.registry_index < observers.len()) {
        last.get()->registry_index = observer.registry_index;
        observers[observer.registry_index] = rstd::move(last);
    }
    stats.observers = observers.len();
}

void GraphData::enqueue(Node &node, InvalidationReason reason) {
    node.dirty = !node.source;
    ++stats.invalidations;
    for (auto &observer : node.watchers) {
        ++stats.observer_visits;
        if (!observer->pending) {
            observer.get()->pending = true;
            if (!pending.is_empty() && pending[pending.len() - usize(1)]->order > observer->order)
                pending_ordered = false;
            pending.push(observer.clone());
        }
        observer.get()->reason = reason;
    }
}

void GraphData::notify() {
    if (closed) {
        pending.clear();
        pending_ordered = false;
        for (auto &observer : observers) {
            observer.get()->reason = InvalidationReason::Closed;
            pending.push(observer.clone());
        }
    }
    if (pending.is_empty())
        return;
    auto batch = rstd::exchange(pending, MemoryVector<Rc<Observer>> { memory_allocator(MemoryKind::Composition) });
    if (!rstd::exchange(pending_ordered, true) && batch.len() > usize(1))
        rstd::slice_::sort_unstable_by(batch.as_mut_slice().as_mut_ref(), [](const auto &a, const auto &b) {
            return a->order < b->order;
        });
    for (auto &observer : batch) {
        if (!observer->active)
            continue;
        observer.get()->pending = false;
        ++stats.notifications;
        observer.get()->schedule->operator()({ observer->value, epoch, observer->reason, observer->computed });
        if (closed)
            observer.get()->active = false;
    }
    batch.clear();
    if (pending.is_empty())
        pending = rstd::move(batch);
}

auto GraphData::edge_from(NodeId from, NodeId target) const -> GraphEdge {
    if (from.graph == id)
        return { target, {} };
    return { target, self };
}

auto GraphData::follow(const GraphEdge &edge) const -> Rc<Node> {
    if (edge.id.graph == id)
        return resolve(edge.id);
    auto remote = edge.remote.upgrade();
    return remote && !(*remote)->closed ? (*remote)->resolve(edge.id) : Rc<Node> {};
}

namespace {
thread_local Version traversal_id {};

struct Vertex {
    Rc<GraphData> graph;
    Rc<Node> node;

    auto adjacent(const GraphEdge &edge) const -> Vertex {
        auto owner = edge.id.graph == graph->id ? graph.clone() : edge.remote.upgrade().unwrap_or(Rc<GraphData> {});
        if (!owner || owner->closed)
            return {};
        auto next = owner->resolve(edge.id);
        return { rstd::move(owner), rstd::move(next) };
    }
};

struct Changes {
    Vec<Vertex> nodes;
    Vec<Rc<GraphData>> graphs;
    bool has_consumers {};

    void add(GraphData &graph, NodeId id) {
        if (auto node = graph.resolve(id)) {
            has_consumers |= !node->consumers.is_empty();
            nodes.push({ graph.self.upgrade().unwrap(), rstd::move(node) });
        }
    }

    // Check all reached graphs before publishing any write or invalidation.
    auto collect(GraphData &origin, bool writing) -> Option<StateError> {
        if (!has_consumers) {
            graphs.push(origin.self.upgrade().unwrap());
            return None();
        }
        const auto visit = ++traversal_id;
        auto view = ligraph::traversal_view<Vertex, StateError>(
            [](const Vertex &) -> Result<empty, StateError> {
                return Ok(empty {});
            },
            [](Vertex current) {
                auto neighbors = rstd::iter::from_fn([current = rstd::move(current), index = usize()]() mutable -> Option<Vertex> {
                    while (index < current.node->consumers.len()) {
                        auto next = current.adjacent(current.node->consumers[index++]);
                        if (next.node)
                            return Some(rstd::move(next));
                    }
                    return None();
                });
                return Result<decltype(neighbors), StateError>(Ok(rstd::move(neighbors)));
            });
        auto roots = rstd::exchange(nodes, {});
        auto work = ligraph::bfs(rstd::move(view), roots.as_slice(), [visit](Vertex vertex) {
                        if (vertex.node->marked == visit)
                            return false;
                        vertex.node.get()->marked = visit;
                        return true;
                    }).unwrap();
        while (auto next = work.next()) {
            auto vertex = rstd::move(*next).unwrap();
            auto &owner = *vertex.graph.get();
            if (owner.propagation != visit) {
                if (writing && &owner != &origin && (owner.busy() || owner.write_blocks))
                    return Some(StateError::Reentrant);
                owner.propagation = visit;
                graphs.push(vertex.graph.clone());
            }
            nodes.push(rstd::move(vertex));
        }
        return None();
    }

    void publish(InvalidationReason reason) {
        for (auto &graph : graphs)
            ++graph.get()->epoch;
        for (auto &vertex : nodes)
            if (!vertex.graph->closed)
                vertex.graph.get()->enqueue(*vertex.node.get(), reason);
        nodes.clear();
    }

    void dispatch(GraphData &origin) {
        for (auto &graph : graphs) {
            if (graph.get() != &origin && graph->busy()) {
                // A retirement can reach a graph whose read batch is still open.
                graph = {};
                continue;
            }
            graph.get()->notifying = true;
        }
        for (auto &graph : graphs)
            if (graph)
                graph.get()->notify();
        for (auto &graph : graphs)
            if (graph)
                graph.get()->notifying = false;
        for (auto &graph : graphs)
            if (graph)
                graph.get()->cleanup();
    }
};

void detach_inputs(GraphData &graph, const Node &node) {
    for (const auto &edge : node.dependencies) {
        if (graph.closing && edge.id.graph == graph.id)
            continue;
        if (auto upstream = graph.follow(edge))
            upstream.get()->consumers.retain([&](const GraphEdge &other) {
                return other.id != node.id;
            });
    }
}
} // namespace

auto GraphData::invalidate(NodeId value) -> Result<empty, StateError> {
    auto node = resolve(value);
    if (!node)
        return Err(StateError::SourceGone);
    Changes changes;
    changes.add(*this, value);
    if (auto error = changes.collect(*this, true))
        return Err(*error);
    node.get()->force = true;
    changes.publish(InvalidationReason::Changed);
    changes.dispatch(*this);
    return Ok(empty {});
}

void GraphData::retire(NodeId value) {
    auto node = resolve(value);
    if (!node || closed || node->retire)
        return;
    node.get()->retire = true;
    retiring.push(NodeId(value));
    cleanup();
}

void GraphData::cleanup() {
    if (busy() || closed || (retiring.is_empty() && pending.is_empty() && !closing))
        return;
    cleaning = true;
    while (!retiring.is_empty() || !pending.is_empty()) {
        if (!pending.is_empty()) {
            notifying = true;
            notify();
            notifying = false;
            continue;
        }
        auto retired = rstd::exchange(retiring, {});
        Changes changes;
        for (auto value : retired)
            changes.add(*this, value);
        changes.collect(*this, false);
        changes.publish(InvalidationReason::SourceGone);
        for (auto value : retired) {
            ++stats.retirement_visits;
            auto &slot = slots[value.slot];
            auto node = rstd::exchange(slot.node, {});
            ++slot.generation;
            free_slots.push(usize(value.slot));
            detach_inputs(*this, *node);
            stats.edges -= node->dependencies.len();
            --stats.nodes;
        }
        if (retiring.is_empty()) {
            retired.clear();
            retiring = rstd::move(retired);
        }
        changes.dispatch(*this);
    }
    if (closing) {
        Changes changes;
        for (auto &slot : slots)
            if (slot.node) {
                for (const auto &edge : slot.node->consumers)
                    if (edge.id.graph != id) {
                        changes.add(*this, slot.node->id);
                        break;
                    }
                detach_inputs(*this, *slot.node);
            }
        closing = false;
        changes.collect(*this, false);
        closed = true;
        changes.publish(InvalidationReason::SourceGone);
        changes.dispatch(*this);
        observers.clear();
        slots.clear();
        stats.nodes = stats.edges = stats.observers = usize();
    }
    cleaning = false;
}

void Subscription::disconnect() {
    if (!observer_)
        return;
    observer_.get()->active = false;
    if (auto graph = graph_.upgrade())
        graph->get()->detach(*observer_.get());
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

auto Subscription::graph() const -> GraphView {
    auto data = graph_.upgrade();
    return data ? GraphView(*data) : GraphView {};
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

static auto contains_id(const Vec<GraphEdge> &values, NodeId id) -> bool {
    for (const auto &key : values)
        if (key.id == id)
            return true;
    return false;
}

auto GraphData::would_cycle(const Node &node, const GraphEdge &dependency) -> bool {
    if (node.consumers.is_empty())
        return false;
    const auto visit = ++traversal_id;
    Vec<Vertex> work;
    Vertex origin { self.upgrade().unwrap(), {} };
    work.push(origin.adjacent(dependency));
    while (auto vertex = work.pop()) {
        auto &upstream = vertex->node;
        if (!upstream || upstream->source || upstream->marked == visit)
            continue;
        if (upstream->id == node.id)
            return true;
        upstream.get()->marked = visit;
        for (const auto &edge : upstream->dependencies)
            work.push(vertex->adjacent(edge));
    }
    return false;
}

auto EvalContext::read_node(const GraphView &view, NodeId id, rstd::any::TypeId type, Version &epoch) -> Result<Rc<Node>, StateError> {
    if (active_ != this || ReadTracking::current() != this)
        return Err(StateError::Reentrant);
    Rc<GraphData> remote;
    if (id.graph != graph_.id) {
        if (!node_.automatic || !id.graph)
            return Err(StateError::WrongGraph);
        auto opened = view.open();
        if (opened.is_err())
            return Err(opened.unwrap_err());
        remote = opened.unwrap();
        if (remote->notifying || remote->publishing || remote->cleaning)
            return Err(StateError::Reentrant);
    }
    if (!node_.automatic && !contains_id(node_.dependencies, id))
        return Err(StateError::UndeclaredDependency);
    auto &owner = remote ? *remote.get() : graph_;
    auto ensured = owner.ensure(id);
    if (remote)
        owner.cleanup();
    if (owner.closed)
        return Err(StateError::Closed);
    auto dependency = owner.resolve(id);
    if (!dependency)
        return Err(StateError::SourceGone);
    if (dependency->type != type)
        return Err(StateError::TypeMismatch);
    if (node_.automatic && !contains_id(reads_, id)) {
        // A failed upstream may still be needed for recovery, but never install a back edge.
        if (ensured.is_err())
            for (auto active : owner.evaluating)
                if (active == id)
                    return Err(StateError::Cycle);
        auto edge = owner.edge_from(node_.id, id);
        if (!dependency->source && !contains_id(node_.dependencies, id) && graph_.would_cycle(node_, edge))
            return Err(StateError::Cycle);
        reads_.push(rstd::move(edge));
    }
    if (ensured.is_err())
        return Err(ensured.unwrap_err());
    epoch = owner.epoch;
    return Ok(rstd::move(dependency));
}

auto GraphData::replace_dependencies(Node &node, Vec<GraphEdge> reads, bool succeeded) -> Option<StateError> {
    auto committed = reads.len();
    if (!succeeded) {
        Vec<GraphEdge> recovery;
        for (usize i {}; i < node.committed_dependencies; ++i)
            if (follow(node.dependencies[i]))
                recovery.push(GraphEdge(node.dependencies[i]));
        committed = recovery.len();
        for (auto &edge : reads)
            if (!contains_id(recovery, edge.id))
                recovery.push(rstd::move(edge));
        reads = rstd::move(recovery);
    }
    const auto other_edges = stats.edges - node.dependencies.len();
    if (reads.len() > limits.edges - other_edges)
        return Some(StateError::Capacity);
    for (const auto &edge : reads)
        if (!follow(edge))
            return Some(StateError::SourceGone);
    for (const auto &edge : node.dependencies)
        if (!contains_id(reads, edge.id))
            if (auto upstream = follow(edge))
                upstream.get()->consumers.retain([&](const GraphEdge &other) {
                    return other.id != node.id;
                });
    for (const auto &edge : reads)
        if (!contains_id(node.dependencies, edge.id))
            follow(edge).get()->consumers.push(edge_from(edge.id, node.id));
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
    if (limits.evaluation_depth == usize() || (EvalContext::active_ && EvalContext::active_->remaining_ == usize()))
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
            for (const auto &dependency : node.get()->dependencies) {
                auto upstream = follow(dependency);
                if (upstream && !upstream.get()->source && (upstream.get()->dirty || !upstream.get()->evaluated))
                    work.push({ dependency.id, false });
            }
            continue;
        }
        evaluating.pop();
        Vec<Version> versions;
        Option<StateError> error;
        bool changed = node->force || !node->evaluated || node->dependencies.len() != node->versions.len();
        for (const auto &dependency : node.get()->dependencies) {
            auto upstream = follow(dependency);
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
                for (const auto &edge : node->dependencies) {
                    auto upstream = follow(edge);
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
    if (data_->epoch != epoch_ || !data_.get()->evaluating.is_empty())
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
    if (data.get()->notifying || data.get()->publishing || data.get()->cleaning || !data.get()->evaluating.is_empty() || data.get()->reads ||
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
    Vec<usize> changed;
    Changes changes;
    for (usize i {}; i < writes_.len(); ++i) {
        auto &write = writes_[i];
        auto node = data.get()->resolve(write.id);
        if (write.observation && (!node || node->retire))
            continue;
        if (!node.get()->equal->operator()(node.get()->current, write.value)) {
            changes.add(*data.get(), write.id);
            changed.push(usize(i));
        }
    }
    if (!changed.is_empty()) {
        if (auto error = changes.collect(*data.get(), true)) {
            data.get()->publishing = false;
            data.get()->cleanup();
            return Err(*error);
        }
        ++data.get()->stats.commits;
        for (auto i : changed) {
            auto &write = writes_[i];
            auto node = data->resolve(write.id);
            write.value = rstd::exchange(node.get()->current, rstd::move(write.value));
            ++node.get()->version;
        }
        changes.publish(InvalidationReason::Changed);
    }
    data.get()->publishing = false;
    data.get()->transaction = false;
    data_ = {};
    if (!changed.is_empty())
        changes.dispatch(*data.get());
    else
        data.get()->cleanup();
    writes_.clear();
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
        for (auto &observer : observers_) {
            observer.get()->active = false;
            if (auto node = data_->resolve(observer->value))
                --node.get()->reserved_watchers;
        }
        for (auto id : cells_)
            data_.get()->retire(id);
    }
    finish_reads();
    --data_.get()->observations;
    --data_.get()->write_blocks;
    data_.get()->cleanup();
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

auto ObservationBatch::validate_version(NodeId value, Version version) -> Result<bool, StateError> {
    if (!reading_)
        return Err(StateError::Reentrant);
    auto available = ready();
    if (available.is_err())
        return Err(available.unwrap_err());
    auto refreshed = data_.get()->ensure(value);
    if (refreshed.is_err())
        return Err(refreshed.unwrap_err());
    return Ok(data_->resolve(value)->version == version);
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
    for (auto &observer : observers_) {
        auto node = data_->resolve(observer->value);
        --node.get()->reserved_watchers;
        if (observer->active)
            data_.get()->attach(observer);
    }
    published_ = true;
}

Graph::Graph(GraphLimits limits)
    : data_(rstd::rc::make_rc_in<GraphData>(memory_allocator(MemoryKind::Composition), limits)) {
    data_.get()->self = data_.downgrade();
}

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
