export module vui.js:modules;
import :engine;
import :l10n;
import :native;
import :hooks;
import vecjs;
import vecjs.host;
import vui.compose;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::js::detail {
auto Engine::native_tag(NativeView render) -> Root {
    for (auto entry : controls.values())
        if (entry->render == render)
            return pin(Value::Object(entry->type));
    auto tag = runtime.heap().make_object();
    cx::require(tag.is_ok(), "cannot create native component"_str);
    auto id = tag->value().as_Object().id;
    (void)controls.insert(id.slot, Control { id, render, cx::DynamicComponentType { id } });
    return tag.unwrap();
}

void Engine::install(rstd::initializer_list<NativeModule> modules) {
    for (const auto &bindings : modules) {
        auto exports = Vec<vecjs::HostModuleExport>::with_capacity(bindings.components.len() + bindings.host.functions.len());
        for (const auto &component : bindings.components) {
            cx::require(component.render && !component.name.is_empty(), "invalid native component"_str);
            exports.push({ name(component.name), native_tag(component.render) });
        }
        if (bindings.messages)
            exports.push(bind_messages(*this, *bindings.messages));
        auto added = bindings.host.install_with(runtime, loader, rstd::move(exports), [this](NativeFunction::Invoke invoke) {
            return page_callback(*this, [invoke](Engine &, vecjs::HostContext context, slice<Value> args) {
                return invoke(context, args);
            });
        });
        if (added.is_err())
            diagnostic(added.unwrap_err());
    }
    auto native = loader.register_builtin(name("vui:hooks"_str), hooks(*this));
    if (native.is_err())
        diagnostic(native.unwrap_err());
    auto parse = [this](ref<str> id, ref<str> source) {
        auto parsed = vecjs::parse_module(vecjs::Source(name(source), String::make(id)));
        if (parsed.is_err())
            diagnostic(parsed.unwrap_err());
        ++parsed_builtins;
        return parsed.unwrap();
    };
    // Script uses non-atomic Rc. Each page still links fresh bindings in its own realm.
    static thread_local const auto jsx = parse("vui/jsx-runtime"_str, R"JS(
        const tags = new WeakMap()
        export function native(name) {
            const component = props => jsx(name, props, 0)
            tags.set(component, name)
            return component
        }
        export function jsx(type, props, site) {
            const tag = tags.get(type) ?? type
            if (!Object.hasOwn(props, "key")) return { type: tag, props, site }
            const { key, ...values } = props
            return { type: tag, props: values, key, site }
        }
    )JS"_str);
    static thread_local const auto ui = parse("vui"_str, R"JS(
        import { jsx, native } from "vui/jsx-runtime"
        import { create, read } from "vui:hooks"
        export { state, remember, effect, useLocale } from "vui:hooks"

        export const Column = native("Column"), Row = native("Row"), Stack = native("Stack")
        export const Text = native("Text"), Button = native("Button"), Slot = native("Slot")
        export const LazyColumn = native("LazyColumn"), ScrollView = native("ScrollView")
        export const PopupHost = native("PopupHost"), Popup = native("Popup")

        export function createLocal(fallback) {
            const token = create()
            function Provider({ value, children }) {
                return jsx("Provider", { token, value, children }, 0)
            }
            return { Provider, read: () => read(token, fallback) }
        }

        function chain(ops) {
            return {
                ops,
                padding: value => chain([...ops, ["padding", value]]),
                background: value => chain([...ops, ["background", value]]),
                clip: value => chain([...ops, ["clip", value]])
            }
        }
        export function modifier() { return chain([]) }
    )JS"_str);
    for (const auto *script : { &jsx, &ui }) {
        auto registered = loader.register_builtin(name(script->source().name()), *script);
        if (registered.is_err())
            diagnostic(registered.unwrap_err());
    }
}

void Engine::evaluate(Result<vecjs::ModuleId, vecjs::host::ModuleLoadFailure> loaded, bool trusted_package) {
    if (loaded.is_err()) {
        auto failure = loaded.unwrap_err();
        if (!failure.detail.is_empty())
            error(rstd::move(failure.detail));
        diagnostic(failure.diagnostic);
    }
    auto graph = runtime.link_module_graph(loader.graph(), loaded.unwrap());
    if (graph.is_err())
        diagnostic(graph.unwrap_err());
    linked = Some(graph.unwrap());
    if (run_options.bytecode)
        loader.restore_bytecode(runtime, *linked, trusted_package);
    auto evaluated = runtime.evaluate_module_graph(*linked, run_options);
    if (evaluated.is_err())
        diagnostic(evaluated.unwrap_err());
    auto result = evaluated.unwrap();
    checked(result, "page initialization threw"_str);
    cx::require(callable(resolve("default"_str).value()), "expected a default function component"_str);
}
}
