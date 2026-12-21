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
    if (options.inputs)
        options.inputs->track(path);
    auto file = detail::FileModuleLoader::canonical_path(path);
    if (!file)
        return Err(String::make("page file not found"_str));
    auto engine = rstd::rc::make_rc<detail::Engine>(detail::FileModuleLoader::parent_directory(*file),
                                                    vecjs::RunOptions { .bytecode = options.bytecode },
                                                    options.inputs);
    return initialize(rstd::move(engine), modules, options, [path](auto &loader, bool trusted) {
        return loader.load_entry(path, trusted);
    });
}

auto Page::load_package(slice<u8> bytes, rstd::initializer_list<NativeModule> modules, PageOptions options) -> Result<Page, String> {
    auto engine = rstd::rc::make_rc<detail::Engine>(vecjs::RunOptions { .bytecode = options.bytecode });
    return initialize(rstd::move(engine), modules, options, [bytes](auto &loader, bool trusted) {
        return loader.load_package(bytes, trusted);
    });
}

auto Page::initialize(rstd::rc::Rc<detail::Engine> engine, rstd::initializer_list<NativeModule> modules, PageOptions options, auto load)
    -> Result<Page, String> {
    engine.get()->weak = engine.downgrade();
    try {
        engine.get()->install(modules);
        auto &loader = engine.get()->loader;
        auto loaded = load(loader, options.trusted_package);
        loader.detach_inputs();
        engine.get()->evaluate(rstd::move(loaded), options.trusted_package);
        return Ok(Page(rstd::move(engine)));
    } catch (compose::ComposeError &failure) {
        return Err(rstd::move(failure.operation));
    }
}

auto Page::package_stats() const -> vecjs::host::PackageStats { return engine_->loader.package_stats(); }
auto Page::bytecode_stats() const -> vecjs::BytecodeStats { return engine_->runtime.bytecode_stats(); }
auto Page::parsed_builtins() const -> usize { return engine_->parsed_builtins; }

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
    engine_.get()->sweep_handles();
}
void Page::close() {
    engine_.get()->closed = true;
    engine_.get()->handles.clear();
}
auto Page::take_cleanup_error() -> String { return rstd::exchange(engine_.get()->cleanup_error, String {}); }
}
#endif
