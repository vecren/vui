module vui.js;

#if LITO_FEAT_JS
import :engine;
import vecjs;
import vecjs.host;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::js {
auto Page::load(ref<rstd::path::Path> path, rstd::initializer_list<NativeComponent> components, PageOptions options) -> Result<Page, String> {
    if (!components.size())
        return load_with(path, {}, options);
    return load_with(path, { { "vui/native"_str, slice<NativeComponent>::from_raw_parts(components.begin(), usize(components.size())) } }, options);
}

auto Page::load_with(ref<rstd::path::Path> path, rstd::initializer_list<NativeModule> modules, PageOptions options) -> Result<Page, String> {
    auto file = detail::FileModuleLoader::canonical_path(path);
    if (!file)
        return Err(String::make("page file not found"_str));
    auto engine = rstd::rc::make_rc<detail::Engine>(detail::FileModuleLoader::parent_directory(*file),
                                                    vecjs::RunOptions { .bytecode = options.bytecode });
    return initialize(rstd::move(engine), modules, [path](auto &loader) {
        return loader.load_entry(path);
    });
}

auto Page::load_package(slice<u8> bytes, rstd::initializer_list<NativeModule> modules, PageOptions options) -> Result<Page, String> {
    auto engine = rstd::rc::make_rc<detail::Engine>(vecjs::RunOptions { .bytecode = options.bytecode });
    return initialize(rstd::move(engine), modules, [bytes](auto &loader) {
        return loader.load_package(bytes);
    });
}

auto Page::initialize(rstd::rc::Rc<detail::Engine> engine, rstd::initializer_list<NativeModule> modules, auto load)
    -> Result<Page, String> {
    engine.get()->weak = engine.downgrade();
    try {
        engine.get()->install(modules);
        engine.get()->evaluate(load(engine.get()->loader));
        return Ok(Page(rstd::move(engine)));
    } catch (compose::ComposeError &failure) {
        return Err(rstd::move(failure.operation));
    }
}

auto Page::content() const -> compose::Element {
    auto root = engine_.get()->resolve("default"_str);
    auto props = engine_.get()->runtime.heap().make_object();
    compose::require(props.is_ok(), "cannot create root props"_str);
    return engine_.get()->component(root.value(), props->value());
}

auto Page::invoke(ref<str> export_name) const -> compose::ComposeResult<empty> {
    try {
        auto function = engine_.get()->resolve(export_name);
        engine_.get()->call(function.value(), {});
        return Ok(empty {});
    } catch (compose::ComposeError &failure) {
        return Err(rstd::move(failure));
    }
}

void Page::collect() {
    auto &runtime = engine_.get()->runtime;
    auto cleared = runtime.clear_kept_objects();
    if (cleared.is_err())
        detail::diagnostic(cleared.unwrap_err());
    runtime.heap().collect();
}
void Page::close() { engine_.get()->closed = true; }
auto Page::take_cleanup_error() -> String { return rstd::exchange(engine_.get()->cleanup_error, String {}); }
}
#endif
