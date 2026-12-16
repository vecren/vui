export module vui:state.keyed_store;
import rstd;
import :state.graph;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui::state {
struct StoreObservationLease {
    virtual ~StoreObservationLease() = default;
};
template <class K, class V, class Hash = rstd::hash::RandomState,
          class KeyEqual = ::alloc::collections::DefaultHashEqual<K>, class Equal = ValueEqual>
class KeyedStore {
  public:
    using Key = K;
    class Record {
        Rc<V> value_;
        friend class KeyedStore;
        explicit Record(V value) : value_(rstd::rc::make_rc<V>(rstd::move(value))) {}

      public:
        Record() = default;
        explicit operator bool() const { return bool(value_); }
        auto get() const -> const V * { return value_.get(); }
        auto operator->() const -> const V * { return get(); }
        auto operator*() const -> const V & { return *get(); }
        friend auto operator==(const Record &a, const Record &b) -> bool { return a.get() == b.get(); }
    };

    class Change {
        K key_;
        Record record_;
        friend class KeyedStore;
        Change(K key, Record record) : key_(rstd::move(key)), record_(rstd::move(record)) {}

      public:
        static auto set(K key, V value) -> Change {
            return Change(rstd::move(key), Record(rstd::move(value)));
        }
        static auto erase(K key) -> Change { return Change(rstd::move(key), {}); }
    };

  private:
    using Records = rstd::collections::HashMap<K, Record, Hash, KeyEqual>;
    using Shard = Rc<const Records>;
    static constexpr unsigned shard_count = 64;
    struct Root {
        Shard shards[shard_count];
        auto operator==(const Root &other) const -> bool {
            for (unsigned i = 0; i < shard_count; ++i)
                if (!Shard::ptr_eq(shards[i], other.shards[i]))
                    return false;
            return true;
        }
    };
    struct Slot {
        Cell<Record> cell;
        rstd::rc::Weak<StoreObservationLease> lease;
    };
    using Slots = rstd::collections::HashMap<K, Slot, Hash, KeyEqual>;
    struct Lease final : StoreObservationLease {
        rstd::rc::Weak<Slots> slots;
        K key;
        Lease(rstd::rc::Weak<Slots> owner, K id) : slots(rstd::move(owner)), key(rstd::move(id)) {}
        ~Lease() override {
            if (auto owner = slots.upgrade()) {
                auto slot = (*owner)->get(key);
                if (slot && (*slot)->lease.expired())
                    owner->get()->remove(key);
            }
        }
    };
    Cell<Root> root_;
    Rc<Slots> slots_;
    KeyEqual key_equal_;
    Equal equal_;

    KeyedStore(Cell<Root> root, Hash hash, KeyEqual key_equal, Equal equal)
        : root_(rstd::move(root)), slots_(rstd::rc::make_rc<Slots>(usize(), rstd::move(hash), key_equal)),
          key_equal_(rstd::move(key_equal)), equal_(rstd::move(equal)) {}
    auto shard(const K &key) const -> unsigned {
        return rstd::hash::hash_one(slots_->hasher(), key).to_primitive() % shard_count;
    }
    static auto clone_key(const K &key) -> K { return rstd::as<rstd::clone::Clone>(key).clone(); }
    static auto lookup(const Records *records, const K &key) -> Record {
        if (records)
            if (auto found = records->get(key))
                return **found;
        return {};
    }
    static auto same_records(const Records &records, const Shard &other) -> bool {
        if (!other)
            return records.is_empty();
        if (records.len() != other->len())
            return false;
        auto iter = records.iter();
        while (auto item = iter.next())
            if (*item->template get<1>() != lookup(other.get(), *item->template get<0>()))
                return false;
        return true;
    }
    auto equivalent(const Record &a, const Record &b) const -> bool {
        return a == b || (a && b && equal_(*a, *b));
    }

  public:
    class Observation {
        Value<Record> value_;
        Rc<StoreObservationLease> lease_;
        friend class KeyedStore;
        Observation(Value<Record> value, Rc<StoreObservationLease> lease)
            : value_(rstd::move(value)), lease_(rstd::move(lease)) {}

      public:
        // Keep the observation alive for as long as its Value is used.
        auto value() const -> Value<Record> { return value_; }
        auto lease() const -> Rc<StoreObservationLease> { return lease_.clone(); }
    };

    KeyedStore(const KeyedStore &) = delete;
    KeyedStore(KeyedStore &&) = default;

    static auto create(Graph &graph, Hash hash = {}, KeyEqual key_equal = {}, Equal equal = {})
        -> Result<KeyedStore, StateError> {
        auto root = graph.cell(Root {});
        if (root.is_err())
            return Err(root.unwrap_err());
        return Ok(KeyedStore(root.unwrap(), rstd::move(hash), rstd::move(key_equal), rstd::move(equal)));
    }
    auto graph() const -> GraphView { return root_.value().graph(); }
    auto find(const K &key) const -> Result<Record, StateError> {
        auto snapshot = root_.source_snapshot();
        if (snapshot.is_err())
            return Err(snapshot.unwrap_err());
        return Ok(lookup(snapshot.unwrap().value().shards[shard(key)].get(), key));
    }
    auto find(GraphUpdate &update, const K &key) const -> Result<Record, StateError> {
        auto snapshot = update.read(root_);
        if (snapshot.is_err())
            return Err(snapshot.unwrap_err());
        return Ok(lookup(snapshot.unwrap().value().shards[shard(key)].get(), key));
    }
    template <class F>
    auto for_each(GraphUpdate &update, F visit) const -> Result<empty, StateError> {
        auto snapshot = update.read(root_);
        if (snapshot.is_err())
            return Err(snapshot.unwrap_err());
        for (const auto &shard : snapshot.unwrap().value().shards) {
            if (!shard)
                continue;
            auto entries = shard->iter();
            while (auto entry = entries.next())
                visit(*entry->template get<0>(), **entry->template get<1>());
        }
        return Ok(empty {});
    }
    auto observe(const K &key) -> Result<Observation, StateError> { return observe_impl(key, nullptr); }
    auto observe(ObservationBatch &batch, const K &key) -> Result<Observation, StateError> {
        if (batch.graph() != graph().id())
            return Err(StateError::WrongGraph);
        if (auto ready = batch.ready(); ready.is_err())
            return Err(ready.unwrap_err());
        return observe_impl(key, &batch);
    }

  private:
    auto observe_impl(const K &key, ObservationBatch *batch) -> Result<Observation, StateError> {
        auto record = find(key);
        if (record.is_err())
            return Err(record.unwrap_err());
        if (auto slot = slots_->get(key))
            if (auto lease = (*slot)->lease.upgrade(); lease && (*slot)->cell.source_snapshot().is_ok())
                return Ok(Observation((*slot)->cell.value(), lease.unwrap()));
        Option<ObservationBatch> local;
        if (!batch) {
            auto started = ObservationBatch::begin(graph());
            if (started.is_err())
                return Err(started.unwrap_err());
            local.insert(started.unwrap());
            batch = &*local;
        }
        auto cell = batch->cell(record.unwrap());
        if (cell.is_err())
            return Err(cell.unwrap_err());
        auto lease = rstd::rc::make_rc_as_in<StoreObservationLease, Lease>(
            ::alloc::Global {},
            slots_.downgrade(),
            clone_key(key));
        auto owned = cell.unwrap();
        auto value = owned.value();
        slots_.get()->insert(clone_key(key), { rstd::move(owned), lease.downgrade() });
        if (local)
            local->publish();
        return Ok(Observation(rstd::move(value), rstd::move(lease)));
    }

  public:
    auto replace(K key, V value) -> Result<CommitResult, StateError> {
        const auto change = Change::set(rstd::move(key), rstd::move(value));
        return apply(slice<Change>::from_raw_parts(&change, usize(1)));
    }
    auto erase(K key) -> Result<CommitResult, StateError> {
        const auto change = Change::erase(rstd::move(key));
        return apply(slice<Change>::from_raw_parts(&change, usize(1)));
    }
    auto apply(slice<Change> changes) -> Result<CommitResult, StateError> {
        auto started = begin_update(graph());
        if (started.is_err())
            return Err(started.unwrap_err());
        auto update = started.unwrap();
        auto staged = stage(update, changes);
        if (staged.is_err())
            return Err(staged.unwrap_err());
        return update.commit();
    }
    // Later changes to the same key win, including changes from earlier calls to stage.
    auto stage(GraphUpdate &update, slice<Change> changes) -> Result<empty, StateError> {
        auto root_id = update.writable(root_);
        if (root_id.is_err())
            return Err(root_id.unwrap_err());
        const auto committed = root_.source_snapshot().unwrap();
        const auto staged = update.read(root_).unwrap();
        const auto &before = staged.value();
        auto next = before;
        Rc<Records> drafts[shard_count];
        for (const auto &change : changes) {
            auto i = shard(change.key_);
            auto &draft = drafts[i];
            auto previous = lookup(before.shards[i].get(), change.key_);
            auto current = draft ? lookup(draft.get(), change.key_) : previous;
            if (equivalent(current, change.record_))
                continue;
            auto base = lookup(committed.value().shards[i].get(), change.key_);
            // Reuse the committed handle if later writes restore the original value.
            auto replacement = equivalent(base, change.record_)       ? rstd::move(base)
                               : equivalent(previous, change.record_) ? rstd::move(previous)
                                                                      : change.record_;
            if (!draft)
                draft = before.shards[i]
                            ? rstd::rc::make_rc<Records>(before.shards[i]->clone())
                            : rstd::rc::make_rc<Records>(usize(), slots_->hasher(), key_equal_);
            if (replacement)
                draft.get()->insert(clone_key(change.key_), rstd::move(replacement));
            else
                draft.get()->remove(change.key_);
        }
        for (unsigned i = 0; i < shard_count; ++i) {
            if (!drafts[i] || same_records(*drafts[i].get(), before.shards[i]))
                continue;
            const auto &base = committed.value().shards[i];
            next.shards[i] = same_records(*drafts[i].get(), base) ? base : drafts[i].to_const();
        }
        if (next == before)
            return Ok(empty {});
        Vec<GraphUpdate::Write> writes;
        for (const auto &change : changes) {
            auto slot = slots_->get(change.key_);
            if (!slot)
                continue;
            auto i = shard(change.key_);
            auto record = lookup(next.shards[i].get(), change.key_);
            if (record == lookup(before.shards[i].get(), change.key_))
                continue;
            auto id = update.writable((*slot)->cell);
            if (id.is_err()) {
                // A retained observation may outlive a discarded observation batch.
                auto error = id.unwrap_err();
                if (error == StateError::SourceGone)
                    continue;
                return Err(error);
            }
            writes.push({ .id = id.unwrap(), .value = store(rstd::move(record)), .observation = true });
        }
        writes.push({ root_id.unwrap(), store(rstd::move(next)) });
        update.put_all(rstd::move(writes));
        return Ok(empty {});
    }
};
} // namespace vui::state
