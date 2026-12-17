export module vui.js;

#if LITO_FEAT_JS
export import vui.compose;
export import :native;
import vecjs;
import vecjs.host;
import :engine;
import :modules;
import :render;
using namespace rstd::prelude;

export namespace vui::js {
using PageInputs = vecjs::host::BuildInputs;

struct PageOptions {
    bool bytecode { vecjs::RunOptions {}.bytecode };
    // Only enable when the host guarantees the origin and integrity of the package.
    bool trusted_package {};
    // Borrowed only during file loading, including unsuccessful attempts.
    PageInputs *inputs {};
};

class Page {
    mutable rstd::rc::Rc<detail::Engine> engine_;
    explicit Page(rstd::rc::Rc<detail::Engine> engine) : engine_(rstd::move(engine)) {}
    static auto initialize(rstd::rc::Rc<detail::Engine> engine, rstd::initializer_list<NativeModule> modules, PageOptions options, auto load)
        -> Result<Page, String>;

  public:
    static auto load(ref<rstd::path::Path> path, rstd::initializer_list<NativeComponent> components = {}, PageOptions options = {})
        -> Result<Page, String>;
    static auto load_with(ref<rstd::path::Path> path, rstd::initializer_list<NativeModule> modules, PageOptions options = {})
        -> Result<Page, String>;
    static auto load_package(slice<u8> bytes, rstd::initializer_list<NativeModule> modules = {}, PageOptions options = {})
        -> Result<Page, String>;
    auto package_stats() const -> vecjs::host::PackageStats;
    auto bytecode_stats() const -> vecjs::BytecodeStats;
    auto parsed_builtins() const -> usize;
    auto content() const -> compose::Element;
    auto invoke(ref<str> export_name) const -> compose::ComposeResult<empty>;
    void collect();
    void close();
    auto take_cleanup_error() -> String;
};
}
#endif
