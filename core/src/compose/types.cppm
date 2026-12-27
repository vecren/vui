export module vui.compose:types;
import vui;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

export namespace vui::compose::detail {
inline auto composition_allocator() -> rstd::alloc::SharedAllocator {
    return memory_allocator(vui::MemoryKind::Composition);
}

template <class T, class... Args>
auto make_composition_rc(Args &&...args) -> Rc<T> {
    return rstd::rc::make_rc_in<T>(composition_allocator(), rstd::forward<Args>(args)...);
}

template <class T>
using CompositionBox = Box<T, rstd::alloc::SharedAllocator>;

template <class T>
auto into_composition_vector(Vec<T> values) -> MemoryVector<T> {
    auto result = MemoryVector<T>::with_capacity_in(values.len(), composition_allocator());
    rstd::move(values).into_iter().append_to(result);
    return result;
}

template <class K, class V>
using CompositionMap = rstd::collections::HashMap<K, V, rstd::hash::RandomState,
                                                  ::alloc::collections::DefaultHashEqual<K>,
                                                  rstd::alloc::SharedAllocator>;
}

export namespace vui::compose {
class Key {
    friend class SubcomposeSlots;
    friend struct rstd::Impl<rstd::hash::Hash, Key>;
    String name_;
    Serial number_ {};
    bool named_ {};

  public:
    explicit Key(Serial number) : number_(number) {}
    explicit Key(ref<str> name) : name_(String::make(name)), named_(true) {}
    Key(const Key &other) : name_(String::make(other.name_.as_str())), number_(other.number_), named_(other.named_) {}
    Key(Key &&) = default;
    auto operator=(Key other) -> Key & {
        name_ = rstd::move(other.name_);
        number_ = other.number_;
        named_ = other.named_;
        return *this;
    }
    friend auto operator==(const Key &a, const Key &b) noexcept -> bool {
        return a.named_ == b.named_ && (a.named_ ? rstd::cmp::eq(a.name_, b.name_) : a.number_ == b.number_);
    }
    auto label() const -> String { return named_ ? String::make(name_.as_str()) : rstd::format("{}", number_); }
    auto encoded() const -> String {
        return named_ ? rstd::format("s{}:{}", name_.len(), name_.as_str()) : rstd::format("n{}", number_);
    }
};
} // namespace vui::compose

export namespace rstd {
template <>
struct Impl<cmp::PartialEq<vui::compose::Key>, vui::compose::Key> : cmp::PartialEqFromOperator<vui::compose::Key> {};
template <>
struct Impl<cmp::Eq, vui::compose::Key> {};
template <>
struct Impl<hash::Hash, vui::compose::Key> : ImplBase<vui::compose::Key> {
    template <Impled<hash::Hasher> H>
    void hash(H &state) const noexcept {
        const auto &key = this->self();
        hash::hash_into(key.named_, state);
        if (key.named_)
            hash::hash_into(key.name_, state);
        else
            hash::hash_into(key.number_, state);
    }
};
} // namespace rstd

export namespace vui::compose {
struct CallSite {
    Serial id {};
    rstd::source_location source;
    const char *diagnostic_name {};
};
struct CallIdentity {
    Serial site {}, occurrence {};
    Vec<Key> groups;
    // Optional static label; it does not participate in identity or keys.
    const char *diagnostic_name {};
    explicit CallIdentity(Serial value = 0, Serial index = 0) : site(value), occurrence(index) {}
    CallIdentity(const CallIdentity &other)
        : site(other.site), occurrence(other.occurrence), diagnostic_name(other.diagnostic_name) {
        for (const auto &key : other.groups)
            groups.push(Key(key));
    }
    CallIdentity(CallIdentity &&) = default;
    auto operator=(CallIdentity other) -> CallIdentity & {
        site = other.site;
        occurrence = other.occurrence;
        groups = rstd::move(other.groups);
        diagnostic_name = other.diagnostic_name;
        return *this;
    }
    auto same_group(const CallIdentity &other) const -> bool;
    auto memory_key(Option<Key> explicit_key = {}) const -> Key;
};
enum class ComposeStage {
    Closed,
    Key,
    Type,
    Evaluation,
    State,
    Prepare,
    Publish,
    Input,
    Action,
    Effect,
    Limit,
    External
};
auto compose_operation_name(ComposeStage stage) -> ref<str>;
struct ComposeError {
    ComposeStage stage { ComposeStage::Evaluation };
    Option<UiError> ui;
    Option<state::StateError> state;
    Option<InputError> input;
    Option<UiId> node;
    String path, operation;
    Serial revision {}, attempt {};
    bool committed {};
    rstd::source_location source;
    explicit ComposeError(ComposeStage value = ComposeStage::Evaluation, Option<UiError> error = {})
        : stage(value), ui(error) {}
    ComposeError(const ComposeError &other)
        : stage(other.stage), ui(other.ui), state(other.state), input(other.input), node(other.node),
          path(String::make(other.path.as_str())), operation(String::make(other.operation.as_str())),
          revision(other.revision), attempt(other.attempt), committed(other.committed), source(other.source) {}
    ComposeError(ComposeError &&) = default;
    auto operator=(ComposeError other) -> ComposeError &;
};
template <class T>
using ComposeResult = Result<T, ComposeError>;
[[noreturn]] void fail(ComposeError error, rstd::source_location source = rstd::source_location::current());
void require(bool condition, ref<str> message, rstd::source_location source = rstd::source_location::current());

template <class T>
auto require(ComposeResult<T> result, rstd::source_location source = rstd::source_location::current()) -> T {
    if (result.is_err())
        fail(result.unwrap_err(), source);
    return result.unwrap();
}

template <class T, class E, class Convert>
auto require(Result<T, E> result, Convert convert, rstd::source_location source = rstd::source_location::current())
    -> T {
    if (result.is_err())
        fail(convert(result.unwrap_err()), source);
    return result.unwrap();
}

inline auto state_error(state::StateError error) -> ComposeError {
    ComposeError result(ComposeStage::State);
    result.state = Some(error);
    return result;
}
struct CommitReport {
    Serial revision {}, attempt {}, evaluations {};
    usize created {}, updated {}, destroyed {};
    Serial comparisons {}, skipped {};
    usize visited_groups {};
};
struct ComponentSource {
    rstd::source_location source;
    const char *name {};
};
struct NodeSource {
    rstd::source_location element;
    // From the innermost committed component to the root.
    Vec<ComponentSource> components;
};
struct ComposeDiagnostics {
    Vec<ComposeError> entries;
    Serial omitted {};
};
class EffectLease {
    Option<Box<rstd::dyn<rstd::FnMut<void()>>>> cleanup_;

  public:
    EffectLease() = default;
    template <class F>
    explicit EffectLease(F cleanup) : cleanup_(Some(Box<rstd::dyn<rstd::FnMut<void()>>>::make(rstd::move(cleanup)))) {}
    EffectLease(const EffectLease &) = delete;
    EffectLease(EffectLease &&other)
        : cleanup_(rstd::exchange(other.cleanup_, None<Box<rstd::dyn<rstd::FnMut<void()>>>>())) {}
    auto operator=(EffectLease &&other) -> EffectLease & {
        if (this != &other) {
            close();
            cleanup_ = rstd::exchange(other.cleanup_, None<Box<rstd::dyn<rstd::FnMut<void()>>>>());
        }
        return *this;
    }
    ~EffectLease() { close(); }
    void close() {
        auto callback = rstd::exchange(cleanup_, None<Box<rstd::dyn<rstd::FnMut<void()>>>>());
        if (callback.is_some())
            (**callback)();
    }
};
struct NodeLink {
    UiId id;
    bool active {}, alive { true };
};
class [[clang::annotate("vui.compose.mount-bound.v1")]] NodeRef {
    Rc<NodeLink> link_;

  public:
    NodeRef() : link_(detail::make_composition_rc<NodeLink>()) {}
    explicit NodeRef(Rc<NodeLink> link) : link_(rstd::move(link)) {}
    auto id() const -> ComposeResult<UiId> {
        if (!link_->alive || !link_->active)
            return Err(ComposeError(ComposeStage::Closed));
        return Ok(link_->id);
    }
    auto link() const -> Rc<NodeLink> { return link_.clone(); }
    auto same_instance(const NodeRef &other) const -> bool { return link_.get() == other.link_.get(); }
    friend auto operator==(const NodeRef &a, const NodeRef &b) -> bool { return a.same_instance(b); }
};
class OptionalNodeRef {
    Rc<NodeLink> link_;

  public:
    OptionalNodeRef() = default;
    OptionalNodeRef(const NodeRef &reference) : link_(reference.link()) {}
    auto get() const -> Option<NodeRef> { return link_ ? Some(NodeRef(link_.clone())) : None<NodeRef>(); }
    friend auto operator==(const OptionalNodeRef &a, const OptionalNodeRef &b) -> bool {
        return a.link_.get() == b.link_.get();
    }
};
struct ComposeSignal {
    UiDocument *document {};
    BindingGuard lifetime;
    bool pending { true }, closed {};
    Option<ComposeError> error;
    Serial attempt {};
    rstd::source_location source;
    Serial committed_revision {};
    bool published {};
    ComposeDiagnostics diagnostics;
#if !__is_target_os(unknown)
    rstd::collections::BTreeMap<Serial, rstd::async::AbortOnDropHandle<void>> launched;
#endif
    void close();
    void invalidate();
    void report(ComposeError value, Option<Serial> committed = {});
};
class CommittedContext {
    UiSession &session_;

  public:
    explicit CommittedContext(UiSession &session) : session_(session) {}
    CommittedContext(const CommittedContext &) = delete;
    auto session() -> UiSession & { return session_; }
    auto resolve(const NodeRef &node) -> ComposeResult<UiId>;
};
class [[clang::annotate("vui.compose.context.v2")]] CompositionContext;
class PrepareContext;
class Element;
} // namespace vui::compose
