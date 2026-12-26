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
auto messages(Engine &vm, MessageBundle bundle, ref<str> locale) -> Root {
    return frozen_record(vm, [&](auto define) {
        for (auto entry : bundle.entries) {
            cx::require(entry.format && !entry.name.is_empty(), "invalid message descriptor"_str);
            if (!entry.arity) {
                define(entry.name, vecjs::text(vm.realm, entry.format(locale, {}).as_str()));
                continue;
            }
            auto fn = host(vm, entry.name, entry.arity, [entry, locale](Engine &vm, slice<Value> args) {
                cx::require(args.len() == usize(entry.arity), "wrong message argument count"_str);
                return vecjs::text(vm.realm, entry.format(locale, args).as_str());
            });
            define(entry.name, fn.get());
        }
    });
}
}

auto use_locale(Engine &vm, slice<Value> args) -> Value {
    cx::require(args.is_empty(), "useLocale expects no arguments"_str);
    auto locale = cx::read_locale(*cx::compiler::context());
    auto object = frozen_record(vm, [&](auto define) {
        define("messageLocale"_str, vecjs::text(vm.realm, locale.message_locale.as_str()));
        define("formatLocale"_str, vecjs::text(vm.realm, locale.format_locale.as_str()));
        auto rtl = locale.layout_direction == cx::LayoutDirection::RightToLeft;
        define("layoutDirection"_str, vecjs::text(vm.realm, rtl ? "rtl"_str : "ltr"_str));
    });
    return object.get();
}

auto bind_messages(Engine &vm, MessageBundle bundle) -> vecjs::HostModuleExport {
    cx::require(!bundle.locales.is_empty(), "missing message locales"_str);
    auto id = vm.bundles.len();
    Engine::Bundle stored { bundle, {} };
    stored.cache.resize_with(bundle.locales.len(), [] {
        return None<Root>();
    });
    vm.bundles.push(rstd::move(stored));
    constexpr auto hook = "useMessages"_str;
    return { String::make(hook), host(vm, hook, 0, [id](Engine &engine, slice<Value> args) {
                 cx::require(args.is_empty(), "useMessages expects no arguments"_str);
                 auto locale = cx::read_locale(*cx::compiler::context());
                 auto &binding = engine.bundles[id];
                 auto supported = binding.messages.locales;
                 auto index = l10n::message_locale_index(supported, locale.message_locale.as_str());
                 auto &cached = binding.cache[index];
                 if (!cached)
                     cached = Some(messages(engine, binding.messages, supported[index]));
                 return cached->get();
             }) };
}
}
