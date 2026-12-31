module vui.js;
import :engine;
import vui.compose;
import vecjs;
import vecjs.host;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::js::detail {
auto rgb(Scalar n) -> Color {
    cx::require(n >= 0 && n <= 0xffffff && Scalar(unsigned(n)) == n, "expected a 24-bit RGB color"_str);
    const auto color = unsigned(n);
    return Color::from_srgba8(color >> 16, (color >> 8) & 255, color & 255).unwrap();
}

auto prop_color(const Props &props, ref<str> key, Color fallback) -> Color {
    if (props.get(key).is_undefined())
        return fallback;
    return rgb(props.number(key));
}

[[noreturn]] void error(String message) {
    auto failure = cx::ComposeError(cx::ComposeStage::Evaluation);
    failure.operation = rstd::move(message);
    cx::fail(rstd::move(failure));
}

auto Engine::field(Value object, ref<str> property) -> Value {
    auto target = vecjs::as_object(object);
    cx::require(target != nullptr, "expected an object"_str);
    vecjs::Descriptor entry;
    if (!vecjs::own_descriptor(realm, target, property, entry))
        return Value::undefined();
    cx::require(!entry.accessor, "expected a data property"_str);
    return entry.value;
}

auto Engine::length(Value array) -> Index {
    cx::require(vecjs::is_array(array), "expected an array"_str);
    return Index(field(array, "length"_str).as_number());
}

auto Engine::at(Value array, Index index) -> Value {
    auto target = vecjs::as_object(array);
    cx::require(target && vecjs::is_array(array), "expected an array"_str);
    vecjs::Descriptor entry;
    if (!vecjs::own_index(*target, index, entry))
        return Value::undefined();
    cx::require(!entry.accessor, "expected a data property"_str);
    return entry.value;
}

auto Engine::key(Value value) -> cx::Key {
    if (auto key = vecjs::as_text(value)) {
        cx::require(!key->flat().unpaired, "invalid string key"_str);
        return cx::Key { key->utf8() };
    }
    cx::require(value.is_number(), "expected a string or numeric key"_str);
    const auto number = value.as_number();
    cx::require(number >= -9007199254740991. && number <= 9007199254740991. &&
                    double(rstd::int64_t(number)) == number,
                "expected a safe integer key"_str);
    return cx::Key { Serial(rstd::int64_t(number)) };
}

auto Engine::local(Value id) -> cx::CompositionLocal<Option<Stored>> & {
    cx::require(id.is_number(), "invalid composition local"_str);
    auto index = id.as_number();
    cx::require(index >= 0 && index < double(locals.len().to_primitive()) &&
                    double(Index(index)) == index,
                "unknown composition local"_str);
    return locals[usize(Index(index))];
}

auto Engine::resolve(ref<str> symbol) -> Root {
    cx::require(!closed, "page is closed"_str);
    auto result = loader.read_export(symbol);
    check(result, "module export unavailable"_str);
    return result;
}

auto Engine::invoke(Value function, rstd::initializer_list<Value> args) -> Value {
    cx::require(!closed, "page is closed"_str);
    auto result = vecjs::host::invoke(realm, function, Value::undefined(), slice<Value>::from_raw_parts(args.begin(), usize(args.size())));
    if (result.exit != vecjs::Exit::Return) {
        cx::require(vecjs::callable(function), "expected a JS function"_str);
        check(Root(realm, result), "JS callback threw"_str);
    }
    return result.value;
}

auto Engine::call(Value function, rstd::initializer_list<Value> args) -> Root {
    return Root(realm, invoke(function, args));
}

auto Engine::call_action(Value function, rstd::initializer_list<Value> args) -> cx::ComposeResult<empty> {
    try {
        invoke(function, args);
        return Ok(empty {});
    } catch (cx::ComposeError &failure) {
        failure.stage = cx::ComposeStage::Action;
        return Err(rstd::move(failure));
    }
}

void Engine::check(const Root &result, ref<str> operation) {
    if (result.exit == vecjs::Exit::Return)
        return;
    auto value = result.get();
    if (auto object = vecjs::as_object(value)) {
        vecjs::Descriptor message;
        if (vecjs::own_descriptor(realm, object, "message"_str, message) && !message.accessor)
            value = message.value;
    }
    if (auto text = vecjs::as_text(value))
        error(String::make(text->utf8()));
    error(String::make(operation));
}

auto Engine::text(Value value, unsigned depth) -> String {
    cx::require(depth < 128, "text children are too deeply nested"_str);
    if (vecjs::nullish(value) || vecjs::is_boolean(value))
        return {};
    if (auto string = vecjs::as_text(value))
        return String::make(string->utf8());
    if (value.is_number()) {
        Root converted(realm, vecjs::host_string(realm, value));
        check(converted, "cannot format number"_str);
        return String::make(vecjs::as_text(converted.get())->utf8());
    }
    auto count = length(value);
    cx::require(count <= 65536, "too many text children"_str);
    String label;
    for (Index i {}; i < count; ++i)
        label.push_str(text(at(value, i), depth + 1).as_str());
    return label;
}

auto Props::get(ref<str> property) const -> Value {
    return engine.get()->field(values.get(), property);
}

auto Props::number(ref<str> property, Scalar fallback) const -> Scalar {
    auto value = get(property);
    if (value.is_undefined())
        return fallback;
    cx::require(value.is_number() && finite(Scalar(value.as_number())) && value.as_number() >= 0,
                "expected a nonnegative dimension"_str);
    return Scalar(value.as_number());
}

auto Props::boolean(ref<str> property, bool fallback) const -> bool {
    auto value = get(property);
    if (value.is_undefined())
        return fallback;
    return require_native(vecjs::host::decode_native<bool>(value));
}

auto Props::label() const -> String {
    auto label = get("label"_str);
    return engine.get()->text(label.is_undefined() ? get("children"_str) : label);
}

}

namespace vui::js {
auto NativeProps::realm() const -> vecjs::Realm & { return props_.engine.get()->realm; }
auto NativeProps::read(ref<str> name) const -> vecjs::Root {
    auto &engine = *props_.engine.get();
    compose::require(!engine.closed, "page is closed"_str);
    auto object = vecjs::as_object(props_.values.get());
    compose::require(object != nullptr, "expected props object"_str);
    vecjs::Root result(realm(), vecjs::get(realm(), object, name));
    if (result.exit != vecjs::Exit::Return)
        engine.check(result, rstd::format("getter for {} threw", name).as_str());
    return result;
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
      callable(vecjs::callable(function.get())) {
    if (!content && !callable)
        error(rstd::format("expected a function for {}", name));
}
detail::BoundCallback::BoundCallback(const BoundCallback &) = default;
detail::BoundCallback::BoundCallback(BoundCallback &&) noexcept = default;
auto detail::BoundCallback::operator=(const BoundCallback &) -> BoundCallback & = default;
auto detail::BoundCallback::operator=(BoundCallback &&) noexcept -> BoundCallback & = default;
detail::BoundCallback::~BoundCallback() = default;
auto detail::BoundCallback::realm() -> vecjs::Realm & { return owner.get()->realm; }
auto detail::BoundCallback::active() const -> bool {
    auto live = signal.upgrade();
    return live && !live->get()->closed && !owner->closed;
}
auto detail::BoundCallback::checked(vecjs::Root result) -> vecjs::Root {
    owner.get()->check(result, "cannot encode callback argument"_str);
    return result;
}
auto detail::BoundCallback::invoke(rstd::initializer_list<vecjs::Value> args) -> compose::ComposeResult<empty> {
    return owner.get()->call_action(function.get(), args);
}
void detail::BoundCallback::report(compose::ComposeError error) const {
    if (auto live = signal.upgrade(); live && !live->get()->closed)
        live->get()->report(rstd::move(error));
}
auto detail::BoundCallback::render(compose::CompositionContext &scope, rstd::initializer_list<vecjs::Value> args)
    -> compose::Element {
    auto &vm = *owner.get();
    if (!callable)
        return vm.render(function.get(), scope);
    auto result = vm.call(function.get(), args);
    return vm.render(result.get(), scope);
}
auto detail::BoundCallback::event(compose::Action<bool()> action) -> vecjs::Root {
    return detail::host(*owner.get(), "action"_str, 0, [weak = signal, action = rstd::move(action)](Engine &, slice<Value>) {
        cx::require(!cx::compiler::current(), "cannot run an action while composing"_str);
        auto live = weak.upgrade();
        return Value::boolean(live && !live->get()->closed && action());
    });
}
auto NativeProps::has(ref<str> name) const -> bool { return !props_.get(name).is_undefined(); }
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
    if (value.is_undefined())
        return fallback;
    compose::require(value.is_number() && finite(value.as_number()), "expected a finite number"_str);
    return value.as_number();
}
auto NativeProps::boolean(ref<str> name, bool fallback) const -> bool { return props_.boolean(name, fallback); }
auto NativeProps::action(ref<str> name) const -> compose::Action<compose::ComposeResult<empty>()> {
    return bind(static_cast<compose::Action<compose::ComposeResult<empty>()> *>(nullptr), name, props_.get(name));
}
auto NativeProps::content(ref<str> name) const -> compose::Content {
    return bind(static_cast<compose::Content *>(nullptr), name, props_.get(name));
}
}
