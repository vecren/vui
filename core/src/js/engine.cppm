export module vui.js:engine;
import :native;
import vui.compose;
import vui.jsx;
import vecjs;
import vecjs.host;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

export namespace vui::js::detail {
namespace cx = vui::compose;
using vecjs::Value;
using vecjs::Root;
using vecjs::host::FileModuleLoader;

template <class T>
auto require_native(Result<T, ref<str>> result) -> T {
    if (result.is_err())
        cx::require(false, result.unwrap_err());
    return result.unwrap();
}

struct Engine {
    // The realm must outlive every module, callback and retained value.
    vecjs::Realm realm;
    FileModuleLoader loader;
    Serial link_serial {};
    rstd::rc::Weak<Engine> weak;
    Vec<cx::CompositionLocal<Option<Stored>>> locals;
    struct Bundle {
        MessageBundle messages;
        Vec<Option<Root>> cache;
    };
    Vec<Bundle> bundles;
    usize parsed_builtins {};
    bool closed {};
    String cleanup_error;

    explicit Engine(bool optimize, ref<str> directory = {}, vecjs::host::BuildInputs *inputs = nullptr)
        : realm({ .optimize = optimize }), loader(realm, directory, jsx::runtime_name, inputs) {}
    auto pin(Value value) -> Stored { return Stored(realm, value); }
    auto field(Value object, ref<str> property) -> Value;
    auto length(Value array) -> Index;
    auto at(Value array, Index index) -> Value;
    auto key(Value value) -> cx::Key;
    void check(const Root &result, ref<str> operation);
    auto resolve(ref<str> symbol) -> Root;
    // Consume immediately. Use call when the result must survive JS reentry.
    auto invoke(Value function, rstd::initializer_list<Value> args) -> Value;
    auto call(Value function, rstd::initializer_list<Value> args) -> Root;
    auto call_action(Value function, rstd::initializer_list<Value> args) -> cx::ComposeResult<empty>;
    auto text(Value value, unsigned depth = 0) -> String;
    auto render(Value value, cx::CompositionContext &scope) -> cx::Element;
    auto component(Value function, Value props, Serial site = 0) -> cx::Element;
    auto local(Value id) -> cx::CompositionLocal<Option<Stored>> &;
    void install(rstd::initializer_list<NativeModule> modules);
    void evaluate();
};

auto frozen_record(Engine &vm, auto populate) -> Root {
    auto &r = vm.realm;
    auto target = vecjs::object(r);
    Root object(r, Value::ref(target));
    populate([&](ref<str> key, Value value) {
        auto defined = vecjs::define(r, target, key, { .value = value, .writable = false, .configurable = false });
        cx::require(defined.exit == vecjs::Exit::Return, "cannot define JS property"_str);
    });
    auto frozen = vecjs::unpack_exit(r, vecjs::prevent_extension(r, target));
    cx::require(frozen.exit == vecjs::Exit::Return && frozen.value == Value::boolean(true), "cannot freeze JS object"_str);
    return object;
}

template <class F>
auto page_callback(Engine &vm, F function) {
    return [weak = vm.weak, function = rstd::move(function)](vecjs::Realm &r, Value self, uint32_t n, const Value *argv) noexcept -> Value {
        auto owner = weak.upgrade();
        if (!owner || (*owner)->closed)
            return vecjs::native_result(r, vecjs::type_error(r, "page is closed"_str));
        try {
            return function(*owner->get(), self, n, argv);
        } catch (cx::ComposeError &failure) {
            auto message = failure.operation.is_empty() ? cx::compose_operation_name(failure.stage) : failure.operation.as_str();
            return vecjs::native_result(r, vecjs::type_error(r, message));
        } catch (...) {
            return vecjs::native_result(r, vecjs::type_error(r, "native callback failed"_str));
        }
    };
}

template <class F>
auto host(Engine &vm, ref<str> label, unsigned length, F function) -> Root {
    return vecjs::host::function(vm.realm, label, length, page_callback(vm, [function = rstd::move(function)](Engine &engine, Value self, uint32_t n, const Value *argv) {
                                     auto args = slice<Value>::from_raw_parts(argv, usize(n));
                                     if constexpr (requires { function(engine, self, args); })
                                         return function(engine, self, args);
                                     else
                                         return function(engine, args);
                                 }));
}

template <class T>
auto get_handle(Engine &vm, Value self, ref<str> diagnostic) -> T & {
    auto typed = self.belongs_to(vm.realm) ? vecjs::host::handle<T>(self) : nullptr;
    cx::require(typed != nullptr, diagnostic);
    return *typed;
}

template <class F>
void handle_method(Engine &vm, const Root &object, ref<str> key, unsigned arity, F fn) {
    auto method = host(vm, key, arity, rstd::move(fn));
    auto defined = vecjs::define(vm.realm, vecjs::as_object(object.get()), key, { .value = method.get(), .writable = false, .enumerable = false, .configurable = false });
    cx::require(defined.exit == vecjs::Exit::Return, "cannot define handle method"_str);
}

template <class F>
void handle_property(Engine &vm, const Root &object, ref<str> key, F fn, bool writable = false) {
    auto accessor = host(vm, key, 0, rstd::move(fn));
    auto defined = vecjs::define(vm.realm, vecjs::as_object(object.get()), key, { .getter = accessor.get(), .setter = writable ? accessor.get() : Value::undefined(), .accessor = true, .configurable = false });
    cx::require(defined.exit == vecjs::Exit::Return, "cannot define handle property"_str);
}

auto at_site(Serial site, auto build) -> cx::Element {
    try {
        return build();
    } catch (cx::ComposeError &failure) {
        if (failure.path.is_empty())
            failure.path = rstd::format("JSX site {}", site);
        throw;
    }
}

struct Props {
    mutable Rc<Engine> engine;
    Stored values;
    Serial site {};
    auto get(ref<str> name) const -> Value;
    auto number(ref<str> name, Scalar fallback = 0) const -> Scalar;
    auto boolean(ref<str> name, bool fallback) const -> bool;
    auto label() const -> String;
};

auto rgb(Scalar n) -> Color;
auto prop_color(const Props &, ref<str> key, Color fallback) -> Color;
[[noreturn]] void error(String message);
}
