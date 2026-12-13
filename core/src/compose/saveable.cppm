export module vui.compose:saveable;
import :types;
import :inputs;
import vui;
using namespace rstd::prelude;
using rstd::rc::Rc;
using vui::compose::detail::composition_allocator;

export namespace vui::compose {
enum class SaveableAccess { ReadWrite,
                            ReadOnly };

template <class T>
concept SaveableStateValue =
    rstd::mtp::is_arithmetic<T> || rstd::mtp::same_as<T, bool> || rstd::mtp::same_as<T, String> ||
    rstd::mtp::same_as<T, Point>;

class MemoryPayload final {
    using Value = detail::CompositionBox<rstd::dyn<rstd::any::Any>>;
    Value value_;

  public:
    template <class T>
    explicit MemoryPayload(T source) : value_(Value::make_in(composition_allocator(), rstd::move(source))) {}
    auto type() const -> rstd::any::TypeId { return value_.deref()->type_id(); }
    template <class T>
    auto get() -> T & { return *rstd::any::downcast_mut<T>(value_.deref_mut()).unwrap(); }
    template <class T>
    auto get() const -> const T & { return *rstd::any::downcast_ref<T>(value_.deref()).unwrap(); }
};

struct SavedPathSegment {
    Key key;
    Index kind;
    Index layout;
    rstd::any::TypeId type;
    DynamicComponentType dynamic_type {};
    friend auto operator==(const SavedPathSegment &, const SavedPathSegment &) -> bool = default;
};

struct SavedAddress {
    Key hook;
    Vec<SavedPathSegment> path;

    explicit SavedAddress(Key key) : hook(rstd::move(key)) {}
    SavedAddress(SavedAddress &&) = default;
    SavedAddress(const SavedAddress &other)
        : hook(other.hook), path(Vec<SavedPathSegment>::from(other.path.as_slice())) {}
    auto operator=(SavedAddress &&) -> SavedAddress & = default;
    friend auto operator==(const SavedAddress &a, const SavedAddress &b) -> bool {
        if (a.hook != b.hook || a.path.len() != b.path.len())
            return false;
        for (usize i {}; i < a.path.len(); ++i)
            if (a.path[i] != b.path[i])
                return false;
        return true;
    }
};

struct SavedValue {
    SavedAddress address;
    Rc<MemoryPayload> payload;
};

struct SavedItemValues {
    MemoryVector<SavedValue> values { composition_allocator() };

    auto find(const SavedAddress &address) const -> const MemoryPayload *;
};

struct SavedItemActivation {
    Key key;
    bool valid { true };
};

class SaveableStateHolder {
    struct Entry {
        Key key;
        Rc<SavedItemValues> values;
    };
    MemoryVector<Entry> inactive_ { composition_allocator() };
    MemoryVector<rstd::rc::Weak<SavedItemActivation>> active_ { composition_allocator() };
    Index capacity_ { 128 };

    void trim();
    void discard(const Key &key);

  public:
    void set_capacity(Index capacity);
    void forget(const Key &key);
    auto peek(const Key &key) const -> Rc<SavedItemValues>;
    auto has_writer(const Key &key) const -> bool;
    void activate(const Rc<SavedItemActivation> &item);
    void save(SavedItemActivation &item, Rc<SavedItemValues> values);
};

struct SavedItemSource {
    Rc<SaveableStateHolder> holder;
    Key key;
    SaveableAccess access { SaveableAccess::ReadWrite };

    auto same(const SavedItemSource &other) const -> bool {
        return holder.get() == other.holder.get() && key == other.key && access == other.access;
    }
};

class Element;
template <class... A>
class ContentFor;
using Content = ContentFor<>;

// Copies share one UI-thread store. Capacity limits inactive snapshots only.
class SaveableScope {
    Rc<SaveableStateHolder> holder_;
    friend auto saveable_state_scope(const SaveableScope &, const Key &, Content, SaveableAccess) -> Element;

  public:
    explicit SaveableScope(Index capacity = 128);
    // Discard the snapshot and revoke writeback by the current writer, if any.
    void forget(const Key &key) const;
};

// ReadOnly inherits through nested scopes and never consumes a snapshot.
auto saveable_state_scope(const SaveableScope &scope, const Key &key, Content content,
                          SaveableAccess access = SaveableAccess::ReadWrite) -> Element;
}
