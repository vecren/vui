module vui.js;
import :engine;
import vui.compose;
import vecjs;
import vecjs.host;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::js::detail {
void Engine::sweep_handles() {
    handles.retain([&](const auto &, const auto &entry) {
        return runtime.heap().host_object_id(Value::Object(entry.object), handle_brand).is_some();
    });
    new_handles = 0;
}

auto rgb(Scalar n) -> Color {
    cx::require(n >= 0 && n <= 0xffffff && Scalar(unsigned(n)) == n, "expected a 24-bit RGB color"_str);
    const auto color = unsigned(n);
    return Color::from_srgba8(color >> 16, (color >> 8) & 255, color & 255).unwrap();
}

auto prop_color(const Props &props, ref<str> key, Color fallback) -> Color {
    if (props.get(key).is_Undefined())
        return fallback;
    return rgb(props.number(key));
}

[[noreturn]] void error(String message) {
    auto failure = cx::ComposeError(cx::ComposeStage::Evaluation);
    failure.operation = rstd::move(message);
    cx::fail(rstd::move(failure));
}

[[noreturn]] void diagnostic(const vecjs::Diagnostic &failure) {
    if (failure.source) {
        auto pos = failure.source->position(failure.span.begin);
        error(rstd::format("{}:{}:{} {}", failure.source->name(), pos.line, pos.column, failure.message));
    }
    error(String::make(failure.message));
}

auto Engine::pin(Value value) -> Root {
    auto result = runtime.heap().root(rstd::move(value));
    cx::require(result.is_ok(), "invalid JS reference"_str);
    return result.unwrap();
}

auto Engine::field(const Value &object, const JsString &property) -> Value {
    cx::require(object.is_Object(), "expected an object"_str);
    auto entry = runtime.heap().own_property(object.as_Object().id, property);
    cx::require(entry.is_ok(), "expected a plain object"_str);
    auto data = entry.unwrap();
    cx::require(!data || !data->accessor, "expected a data property"_str);
    return data ? data->value : Value {};
}

auto Engine::length(Value array) -> Index {
    cx::require(runtime.heap().is_array(array).unwrap_or(false), "expected an array"_str);
    auto size = field(array, name("length"_str));
    cx::require(size.is_Number(), "expected an array length"_str);
    return Index(size.as_Number().value);
}

auto Engine::at(Value array, Index index) -> Value {
    return field(array, vecjs::number::to_string(index));
}

auto Engine::key(Value value) -> cx::Key {
    if (value.is_String()) {
        auto &key = value.as_String().value;
        cx::require(key.is_well_formed(), "invalid string key"_str);
        return cx::Key { key.to_utf8_lossy().as_str() };
    }
    cx::require(value.is_Number(), "expected a string or numeric key"_str);
    const auto number = value.as_Number().value;
    cx::require(number >= -9007199254740991. && number <= 9007199254740991. &&
                    double(rstd::int64_t(number)) == number,
                "expected a safe integer key"_str);
    return cx::Key { Serial(rstd::int64_t(number)) };
}

auto Engine::callable(Value value) -> bool {
    return runtime.heap().is_callable(value).unwrap_or(false);
}

auto Engine::local(Value id) -> cx::CompositionLocal<Option<Stored>> & {
    cx::require(id.is_Number(), "invalid composition local"_str);
    auto index = id.as_Number().value;
    cx::require(index >= 0 && index < double(locals.len().to_primitive()) &&
                    double(Index(index)) == index,
                "unknown composition local"_str);
    return locals[usize(Index(index))];
}

auto Engine::resolve(ref<str> symbol) -> Root {
    cx::require(!closed && linked.is_some(), "page is closed"_str);
    auto read = runtime.read_module_graph_export(*linked, name(symbol));
    if (read.is_err())
        diagnostic(read.unwrap_err());
    auto result = read.unwrap();
    return pin(checked(result, "module export unavailable"_str));
}

auto Engine::call(Value function, rstd::initializer_list<Value> args) -> Root {
    cx::require(!closed, "page is closed"_str);
    cx::require(callable(function), "expected a JS function"_str);
    auto called = runtime.call(function, {}, slice<Value>::from_raw_parts(args.begin(), usize(args.size())), run_options);
    if (called.is_err()) {
        auto failure = called.unwrap_err();
        if (failure.is_Diagnostic())
            diagnostic(failure.as_Diagnostic().error);
        error(String::make("invalid JS callback"_str));
    }
    auto execution = called.unwrap();
    return pin(checked(execution, "JS callback threw"_str));
}

auto Engine::call_action(Value function, rstd::initializer_list<Value> args) -> cx::ComposeResult<empty> {
    try {
        call(rstd::move(function), args);
        return Ok(empty {});
    } catch (cx::ComposeError &failure) {
        failure.stage = cx::ComposeStage::Action;
        return Err(rstd::move(failure));
    }
}

auto Engine::checked(const vecjs::Execution &execution, ref<str> operation) -> Value {
    auto &completion = execution.completion();
    auto result = completion.value() ? *completion.value() : Value {};
    if (completion.abrupt()) {
        if (result.is_Object()) {
            auto message = runtime.heap().own_data_property(result.as_Object().id, name("message"_str));
            if (message.is_ok() && *message)
                result = (*message)->value;
        }
        if (result.is_String())
            error(result.as_String().value.to_utf8_lossy());
        error(String::make(operation));
    }
    return result;
}

auto Engine::text(Value value, unsigned depth) -> String {
    cx::require(depth < 128, "text children are too deeply nested"_str);
    if (absent(value) || value.is_Boolean())
        return {};
    if (value.is_String())
        return value.as_String().value.to_utf8_lossy();
    if (value.is_Number())
        return vecjs::number::to_string(value.as_Number().value).to_utf8_lossy();
    auto count = length(value);
    cx::require(count <= 65536, "too many text children"_str);
    String label;
    for (Index i {}; i < count; ++i)
        label.push_str(text(at(value, i), depth + 1).as_str());
    return label;
}

auto Props::get(ref<str> property) const -> Value {
    return engine.get()->field(values.value(), name(property));
}

auto Props::number(ref<str> property, Scalar fallback) const -> Scalar {
    auto value = get(property);
    if (value.is_Undefined())
        return fallback;
    cx::require(value.is_Number() && finite(Scalar(value.as_Number().value)) && value.as_Number().value >= 0,
                "expected a nonnegative dimension"_str);
    return Scalar(value.as_Number().value);
}

auto Props::boolean(ref<str> property, bool fallback) const -> bool {
    auto value = get(property);
    if (value.is_Undefined())
        return fallback;
    return require_native(vecjs::host::decode_native<bool>(value));
}

auto Props::label() const -> String {
    auto label = get("label"_str);
    return engine.get()->text(label.is_Undefined() ? get("children"_str) : label);
}

}

namespace vui::js {
auto NativeProps::runtime() const -> vecjs::Runtime & { return props_.engine.get()->runtime; }
auto NativeProps::read(ref<str> name) const -> vecjs::Execution {
    auto &engine = *props_.engine.get();
    compose::require(!engine.closed, "page is closed"_str);
    auto result = runtime().get(props_.values.value(), detail::name(name));
    if (result.is_err())
        detail::diagnostic(result.unwrap_err());
    auto execution = result.unwrap();
    if (execution.completion().abrupt())
        engine.checked(execution, rstd::format("getter for {} threw", name).as_str());
    return execution;
}
auto NativeProps::decode(compose::NodeRef *, const vecjs::Value &value) const -> compose::NodeRef {
    return detail::get_handle<compose::NodeRef>(*props_.engine.get(), value, "invalid nodeRef"_str);
}
auto NativeProps::decode(compose::LazyState *, const vecjs::Value &value) const -> compose::LazyState {
    return detail::get_handle<compose::LazyState>(*props_.engine.get(), value, "expected a LazyState"_str);
}
auto NativeProps::decode(compose::ScrollState *, const vecjs::Value &value) const -> compose::ScrollState {
    return detail::get_handle<compose::ScrollState>(*props_.engine.get(), value, "expected a ScrollState"_str);
}
detail::BoundCallback::BoundCallback(const Props &props, ref<str> name, vecjs::Value value, bool content, compose::CompositionContext &scope)
    : owner(props.engine.clone()), function(owner.get()->pin(rstd::move(value))), signal(scope.signal()),
      callable(owner.get()->callable(function.value())) {
    if (!content && !callable)
        error(rstd::format("expected a function for {}", name));
}
detail::BoundCallback::BoundCallback(const BoundCallback &) = default;
detail::BoundCallback::BoundCallback(BoundCallback &&) noexcept = default;
auto detail::BoundCallback::operator=(const BoundCallback &) -> BoundCallback & = default;
auto detail::BoundCallback::operator=(BoundCallback &&) noexcept -> BoundCallback & = default;
detail::BoundCallback::~BoundCallback() = default;
auto detail::BoundCallback::runtime() -> vecjs::Runtime & { return owner.get()->runtime; }
auto detail::BoundCallback::active() const -> bool {
    auto live = signal.upgrade();
    return live && !live->get()->closed && !owner->closed;
}
auto detail::BoundCallback::checked(Result<vecjs::Execution, vecjs::Diagnostic> result) -> vecjs::Root {
    if (result.is_err())
        detail::diagnostic(result.unwrap_err());
    return owner.get()->pin(owner.get()->checked(*result, "cannot encode callback argument"_str));
}
auto detail::BoundCallback::invoke(rstd::initializer_list<vecjs::Value> args) -> compose::ComposeResult<empty> {
    return owner.get()->call_action(function.value(), args);
}
void detail::BoundCallback::report(compose::ComposeError error) const {
    if (auto live = signal.upgrade(); live && !live->get()->closed)
        live->get()->report(rstd::move(error));
}
auto detail::BoundCallback::render(compose::CompositionContext &scope, rstd::initializer_list<vecjs::Value> args)
    -> compose::Element {
    auto &vm = *owner.get();
    if (!callable)
        return vm.render(function.value(), scope);
    auto result = vm.call(function.value(), args);
    return vm.render(result.value(), scope);
}
auto NativeProps::has(ref<str> name) const -> bool { return !props_.get(name).is_Undefined(); }
auto NativeProps::string(ref<str> name) const -> String {
    return detail::require_native(vecjs::host::decode_native<String>(props_.get(name)));
}
auto NativeProps::integer(ref<str> name) const -> i32 {
    return detail::require_native(vecjs::host::decode_native<i32>(props_.get(name)));
}
auto NativeProps::text(ref<str> name) const -> String {
    return props_.engine.get()->text(props_.get(name));
}
auto NativeProps::number(ref<str> name, Scalar fallback) const -> Scalar {
    auto value = props_.get(name);
    if (value.is_Undefined())
        return fallback;
    compose::require(value.is_Number() && finite(value.as_Number().value), "expected a finite number"_str);
    return value.as_Number().value;
}
auto NativeProps::boolean(ref<str> name, bool fallback) const -> bool { return props_.boolean(name, fallback); }
auto NativeProps::action(ref<str> name) const -> compose::Action<compose::ComposeResult<empty>()> {
    return bind(static_cast<compose::Action<compose::ComposeResult<empty>()> *>(nullptr), name, props_.get(name));
}
auto NativeProps::content(ref<str> name) const -> compose::Content {
    return bind(static_cast<compose::Content *>(nullptr), name, props_.get(name));
}
}
