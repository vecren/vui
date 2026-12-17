module vui.js:l10n;
import :engine;
import :native;
import vui;
import vui.compose;
import vecjs;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::js::detail {
namespace {
auto record(Engine &vm, auto populate) -> Root {
    auto &heap = vm.runtime.heap();
    auto created = heap.make_object();
    cx::require(created.is_ok(), "cannot create localization object"_str);
    auto object = created.unwrap();
    auto id = object.value().as_Object().id;
    populate([&](ref<str> key, Value value) {
        cx::require(heap.define_data_property(id, { name(key), rstd::move(value), false, true, false }).unwrap_or(false),
                    "cannot define localization property"_str);
    });
    cx::require(heap.prevent_extensions(id).unwrap_or(false), "cannot freeze localization object"_str);
    return object;
}

auto messages(Engine &vm, MessageBundle bundle, ref<str> locale) -> Root {
    return record(vm, [&](auto define) {
        for (auto entry : bundle.entries) {
            cx::require(entry.format && !entry.name.is_empty(), "invalid message descriptor"_str);
            if (!entry.arity) {
                define(entry.name, Value::String(name(entry.format(locale, {}).as_str())));
                continue;
            }
            auto fn = host(vm, entry.name, entry.arity, [entry, locale](Engine &, slice<Value> args) {
                cx::require(args.len() == usize(entry.arity), "wrong message argument count"_str);
                return Value::String(name(entry.format(locale, args).as_str()));
            });
            define(entry.name, fn.value());
        }
    });
}
}

auto use_locale(Engine &vm, slice<Value> args) -> Value {
    cx::require(args.is_empty(), "useLocale expects no arguments"_str);
    auto locale = cx::read_locale(*cx::compiler::context());
    auto object = record(vm, [&](auto define) {
        define("messageLocale"_str, Value::String(name(locale.message_locale.as_str())));
        define("formatLocale"_str, Value::String(name(locale.format_locale.as_str())));
        auto rtl = locale.layout_direction == cx::LayoutDirection::RightToLeft;
        define("layoutDirection"_str, Value::String(name(rtl ? "rtl"_str : "ltr"_str)));
    });
    return object.value();
}

auto bind_messages(Engine &vm, MessageBundle bundle) -> vecjs::HostModuleExport {
    cx::require(!bundle.locales.is_empty(), "missing message locales"_str);
    auto id = vm.bundles.len();
    Engine::Bundle stored { bundle, {} };
    stored.cache.resize(bundle.locales.len(), {});
    vm.bundles.push(rstd::move(stored));
    constexpr auto hook = "useMessages"_str;
    return { name(hook), host(vm, hook, 0, [id](Engine &engine, slice<Value> args) {
        cx::require(args.is_empty(), "useMessages expects no arguments"_str);
        auto locale = cx::read_locale(*cx::compiler::context());
        auto &binding = engine.bundles[id];
        auto supported = binding.messages.locales;
        auto index = l10n::message_locale_index(supported, locale.message_locale.as_str());
        auto &cached = binding.cache[index];
        if (!cached)
            cached = Some(messages(engine, binding.messages, supported[index]));
        return cached->value();
    }) };
}
}
