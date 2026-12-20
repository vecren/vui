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
               Value,
               slice<Value>
                   arguments,
               slice<Value>) -> Result<vecjs::Completion, vecjs::Diagnostic> {
        auto owner = weak.upgrade();
        if (!owner || (*owner)->closed)
            return Ok(context->type_error("page is closed"_str));
        try {
            return function(*owner->get(), context, arguments);
        } catch (cx::ComposeError &failure) {
            return Ok(context->type_error(failure.operation.is_empty() ? cx::compose_operation_name(failure.stage) : failure.operation.as_str()));
        } catch (...) {
            return Ok(context->type_error("native callback failed"_str));
        }
    };
}

template <class F>
auto host(Engine &vm, ref<str> label, unsigned length, F function) -> Root {
    auto callback = page_callback(vm, [function = rstd::move(function)](Engine &engine, vecjs::HostContext, slice<Value> args) -> Result<vecjs::Completion, vecjs::Diagnostic> {
        return Ok(vecjs::Completion::normal(function(engine, args)));
    });
    auto result = vm.runtime.make_host_function(label, length, rstd::move(callback));
    cx::require(result.is_ok(), "cannot bind JS function"_str);
    return result.unwrap();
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

[[noreturn]] void error(String message);
[[noreturn]] void diagnostic(const vecjs::Diagnostic &failure);
}
