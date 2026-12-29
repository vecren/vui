export module vui.js:modules;
import :engine;
import :l10n;
import :native;
import :hooks;
import vecjs;
import vecjs.host;
import vui.compose;
import vui.jsx;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::js::detail {
void Engine::install(rstd::initializer_list<NativeModule> modules) {
    Vec<Root> controls;
    auto native_tag = [&](NativeView render) {
        for (const auto &tag : controls)
            if (*vecjs::host::handle<NativeView>(tag.get()) == render)
                return Root(realm, tag.get());
        auto tag = vecjs::host::make_handle(realm, render);
        controls.push(Root(realm, tag.get()));
        return tag;
    };
    auto registered = [](Result<empty, String> result) {
        if (result.is_err())
            error(result.unwrap_err());
    };
    for (const auto &bindings : modules) {
        auto exports = Vec<vecjs::HostModuleExport>::with_capacity(bindings.components.len() + bindings.host.functions.len());
        for (const auto &component : bindings.components) {
            cx::require(component.render && !component.name.is_empty(), "invalid native component"_str);
            exports.push({ String::make(component.name), native_tag(component.render) });
        }
        if (bindings.messages)
            exports.push(bind_messages(*this, *bindings.messages));
        registered(bindings.host.install_with(realm, loader, rstd::move(exports), [this](NativeFunction::Invoke invoke) {
            return page_callback(*this, [invoke](Engine &vm, Value self, uint32_t n, const Value *argv) {
                return invoke(vm.realm, self, n, argv);
            });
        }));
    }
    registered(loader.register_builtin("vui:hooks"_str, vecjs::BuiltinModule::Exports(hooks(*this))));

    // Modules share compiled code only. Every page owns its bindings and native exports.
    auto install_script = [&](ref<str> id, ref<str> source, Option<vecjs::Module> &module) {
        if (!module) {
            auto compiled = vecjs::compile_module(reinterpret_cast<const char *>(source.as_bytes().as_raw_ptr()),
                                                  {},
                                                  source.len(),
                                                  realm.bytecode_options);
            if (!compiled)
                error(rstd::format("cannot compile {}: {}", id, compiled.unwrap_err()));
            module = compiled.ok();
            ++parsed_builtins;
        }
        registered(loader.register_builtin(id, vecjs::BuiltinModule::Code(vecjs::Module(*module))));
    };
    struct Scripts {
        Option<vecjs::Module> factory, layout, ui;
    };
    static thread_local Scripts cache[2];
    auto &scripts = cache[realm.bytecode_options.optimize];
    install_script(jsx::runtime_name, jsx::runtime, scripts.factory);
    install_script("vui:layout"_str, jsx::layout, scripts.layout);
    install_script("vui"_str, R"JS(
        import { native } from "vui/jsx-runtime"
        import { create, read } from "vui:hooks"
        export { Column, Row, FlowRow, FlowColumn, Grid, Stack, RowItem, ColumnItem, StackItem, loose, columnWidths, Text, modifier } from "vui:layout"
        export { state, remember, effect, useLocale, createNodeRef, createTextFieldState } from "vui:hooks"
        export const TextField = native("TextField"), WithConstraints = native("WithConstraints")
        export { createLazyState, createScrollState } from "vui:hooks"
        export { createSvg, createImage, svgAvailable } from "vui:hooks"
        export const Svg = native("Svg"), Image = native("Image")
        export const AnimatedContent = native("AnimatedContent")

        export const Button = native("Button"), Slot = native("Slot")
        export const LazyColumn = native("LazyColumn"), ScrollView = native("ScrollView")
        export const PopupHost = native("PopupHost"), Popup = native("Popup")

        export function createLocal(fallback) {
            const token = create()
            const Provider = native("Provider", token)
            return { Provider, read: () => read(token, fallback) }
        }
    )JS"_str,
                   scripts.ui);
}

void Engine::evaluate() {
    auto result = loader.evaluate();
    check(result, "page initialization threw"_str);
    cx::require(vecjs::callable(resolve("default"_str).get()), "expected a default function component"_str);
}
}
