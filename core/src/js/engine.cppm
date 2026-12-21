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
using vecjs::JsString;
using vecjs::host::FileModuleLoader;

inline auto name(ref<str> text) -> JsString { return JsString::from_utf8(text); }
inline auto absent(const Value &value) -> bool { return value.is_Undefined() || value.is_Null(); }

template <class T>
auto require_native(Result<T, ref<str>> result) -> T {
    if (result.is_err())
        cx::require(false, result.unwrap_err());
    return result.unwrap();
}

struct Stored {
    Root root;
    auto operator==(const Stored &other) const -> bool {
        return vecjs::same_value(root.value(), other.root.value());
    }
};

struct Engine {
    struct Control {
        vecjs::ObjectId type;
        NativeView render;
        cx::DynamicComponentType identity;
    };
    rstd::collections::HashMap<usize, Control> controls;
    vecjs::Runtime runtime;
    struct Handle {
        vecjs::ObjectId object;
        Box<rstd::dyn<rstd::any::Any>> data;
    };
    vecjs::HostBrand handle_brand;
    rstd::collections::HashMap<usize, Handle> handles;
    unsigned new_handles {};
    Serial link_serial {};
    void sweep_handles();
    const vecjs::RunOptions run_options;
    FileModuleLoader loader;
    Option<vecjs::LinkedModuleGraph> linked;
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

    explicit Engine(vecjs::RunOptions options) : run_options(options) {}
    Engine(JsString directory, vecjs::RunOptions options, vecjs::host::BuildInputs *inputs)
        : run_options(options), loader(rstd::move(directory), jsx::runtime_name, inputs) {}
    auto pin(Value value) -> Root;
    auto field(const Value &object, const JsString &property) -> Value;
    auto length(Value array) -> Index;
    auto at(Value array, Index index) -> Value;
    auto key(Value value) -> cx::Key;
    auto callable(Value value) -> bool;
    auto checked(const vecjs::Execution &execution, ref<str> operation) -> Value;
    auto resolve(ref<str> symbol) -> Root;
    auto call(Value function, rstd::initializer_list<Value> args) -> Root;
    auto call_action(Value function, rstd::initializer_list<Value> args) -> cx::ComposeResult<empty>;
    auto text(Value value, unsigned depth = 0) -> String;
    auto render(Value value, cx::CompositionContext &scope) -> cx::Element;
    auto component(Value function, Value props) -> cx::Element;
    auto local(Value id) -> cx::CompositionLocal<Option<Stored>> &;
    auto native_tag(NativeView render) -> Root;
    void install(rstd::initializer_list<NativeModule> modules);
    void evaluate(Result<vecjs::ModuleId, vecjs::host::ModuleLoadFailure> loaded, bool trusted_package);
};

auto frozen_record(Engine &vm, auto populate) -> Root {
    auto &heap = vm.runtime.heap();
    auto created = heap.make_object();
    cx::require(created.is_ok(), "cannot create JS object"_str);
    auto object = created.unwrap();
    auto id = object.value().as_Object().id;
    populate([&](ref<str> key, Value value) {
        cx::require(heap.define_data_property(id, { name(key), rstd::move(value), false, true, false }).unwrap_or(false),
                    "cannot define JS property"_str);
    });
    cx::require(heap.prevent_extensions(id).unwrap_or(false), "cannot freeze JS object"_str);
    return object;
}

template <class F>
auto page_callback(Engine &vm, F function) {
    return [weak = vm.weak, function = rstd::move(function)](
               vecjs::HostContext context,
               Value receiver,
               slice<Value>
                   arguments,
               slice<Value>) -> Result<vecjs::Completion, vecjs::Diagnostic> {
        auto owner = weak.upgrade();
        if (!owner || (*owner)->closed)
            return Ok(context->type_error("page is closed"_str));
        try {
            return function(*owner->get(), context, receiver, arguments);
        } catch (cx::ComposeError &failure) {
            return Ok(context->type_error(failure.operation.is_empty() ? cx::compose_operation_name(failure.stage) : failure.operation.as_str()));
        } catch (...) {
            return Ok(context->type_error("native callback failed"_str));
        }
    };
}

template <class F>
auto host(Engine &vm, ref<str> label, unsigned length, F function) -> Root {
    auto callback = page_callback(vm, [function = rstd::move(function)](Engine &engine, vecjs::HostContext, const Value &self, slice<Value> args) -> Result<vecjs::Completion, vecjs::Diagnostic> {
        if constexpr (requires { function(engine, self, args); })
            return Ok(vecjs::Completion::normal(function(engine, self, args)));
        else
            return Ok(vecjs::Completion::normal(function(engine, args)));
    });
    auto result = vm.runtime.make_host_function(label, length, rstd::move(callback));
    cx::require(result.is_ok(), "cannot bind JS function"_str);
    return result.unwrap();
}

// The table borrows object identities, never JS roots. Reclaim stale entries after
// explicit collection and during allocation even when VecJS collects internally.
template <class T>
auto make_handle(Engine &vm, T state) -> Root {
    if (++vm.new_handles >= 32)
        vm.sweep_handles();
    auto object = vm.runtime.heap().make_host_object(vm.handle_brand, 0);
    cx::require(object.is_ok(), "cannot create VUI handle"_str);
    auto id = object->value().as_Object().id;
    (void)vm.handles.insert(id.slot, Engine::Handle { id, Box<rstd::dyn<rstd::any::Any>>::make(rstd::move(state)) });
    return object.unwrap();
}

template <class T>
auto get_handle(Engine &vm, const Value &self, ref<str> diagnostic) -> T & {
    cx::require(vm.runtime.heap().host_object_id(self, vm.handle_brand).is_some(), diagnostic);
    auto id = self.as_Object().id;
    auto found = vm.handles.get_mut(id.slot);
    cx::require(found && (*found)->object == id, diagnostic);
    auto typed = rstd::any::downcast_mut<T>((*found)->data.deref_mut());
    cx::require(typed.is_some(), diagnostic);
    return **typed;
}

template <class F>
void handle_method(Engine &vm, const Root &object, ref<str> key, unsigned arity, F fn) {
    auto method = host(vm, key, arity, rstd::move(fn));
    cx::require(vm.runtime.heap().define_data_property(object.value().as_Object().id,
                                                       { name(key), method.value(), false, false, false })
                    .unwrap_or(false),
                "cannot define handle method"_str);
}

template <class F>
void handle_property(Engine &vm, const Root &object, ref<str> key, F fn, bool writable = false) {
    auto accessor = host(vm, key, 0, rstd::move(fn));
    cx::require(vm.runtime.heap().define_accessor_property(object.value().as_Object().id,
                                                           { name(key), accessor.value(), writable ? accessor.value() : Value {}, true, false })
                    .unwrap_or(false),
                "cannot define handle property"_str);
}

struct Props {
    mutable Rc<Engine> engine;
    Root values;
    auto get(ref<str> name) const -> Value;
    auto number(ref<str> name, Scalar fallback = 0) const -> Scalar;
    auto boolean(ref<str> name, bool fallback) const -> bool;
    auto label() const -> String;
    auto click(ref<str> property = "onClick"_str) const -> cx::Action<cx::ComposeResult<empty>()>;
    auto bind_action(ref<str> property, Value function) const -> cx::Action<cx::ComposeResult<empty>()>;
    auto content(ref<str> name = "children"_str) const -> cx::Content;
    auto bind_content(Value child) const -> cx::Content;
    auto styled(cx::Element value, cx::CompositionContext &scope) const -> cx::Element;
};

auto rgb(Scalar n) -> Color;
auto prop_color(const Props &, ref<str> key, Color fallback) -> Color;
[[noreturn]] void error(String message);
[[noreturn]] void diagnostic(const vecjs::Diagnostic &failure);
}
