#include <rstd/macro.hpp>
import rstd;
import vui.examples;
import vui.host.js;
import vui.js;
import vui.testing;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vui;
namespace cx = vui::compose;

namespace {
constexpr Index width = 640, height = 480;

struct Options {
    Option<rstd::path::PathBuf> path;
    unsigned frames {};
    bool smoke {};
    bool file_chooser {};
};

auto parse_args(int argc, char **argv, Options &options) -> bool {
    bool limited {};
    for (int i = 1; i < argc; ++i) {
        auto text = rstd::ffi::CStr::from_ptr(argv[i]).to_str().unwrap_or(""_str);
        if (text == "--file-chooser"_str && !options.file_chooser) {
            options.file_chooser = true;
        } else if (text == "--smoke"_str && !limited && !options.smoke) {
            options.smoke = true;
        } else if (text == "--frames"_str && !limited && !options.smoke && i + 1 < argc) {
            char *args[] { argv[0], argv[++i] };
            if (!examples::frame_limit(2, args, options.frames))
                return false;
            limited = true;
        } else if (!text.is_empty() && !text.starts_with("-"_str) && !options.path) {
            options.path = Some(rstd::path::PathBuf::from(text));
        } else {
            return false;
        }
    }
    return options.path.is_some();
}

auto mount(UiDocument &ui) -> Result<UiId, UiError> {
    auto service = Box<vectext::SystemTextService>::make();
    rstd_try(ui.set_text_service(Box<TextService>::from_raw(
        rstd::move(service).into_raw().template cast<TextService>())));
    auto root = rstd_try(ui.create<Stack>(examples::block(width, height, examples::theme::canvas)));
    rstd_try(ui.mount(root));
    return Ok(root);
}

auto smoke(UiSession &session, cx::Composition &composition) -> int {
    testing::UiTest test(session, { { width, height }, 1, 1 });
    auto frame = test.pump();
    if (examples::composition_status(composition).is_err())
        return 1;
    if (frame.is_err()) {
        rstd::io::eprintln("UI advance failed at stage {}", unsigned(frame.unwrap_err().stage));
        return 1;
    }
    auto result = composition.last_result();
    if (!result || result->is_err()) {
        rstd::io::eprintln("page did not commit");
        return 1;
    }
    auto report = result->unwrap();
    rstd::io::println("page mounted evaluations={} created={}", report.evaluations, report.created);
    return 0;
}

auto window(examples::Application &app, UiId root, cx::Composition &composition, unsigned frames) -> int {
    auto result = app.run(frames, [&](const SurfaceInfo &surface) {
        auto size = surface.logical_size;
        app.session.document().set_layout(root, LayoutStyleBuilder{}.width(size.width).height(size.height).build()).unwrap();
    }, [&](const AdvanceResult &) {
        return examples::composition_status(composition);
    }, [] {});
    if (result)
        (void)examples::composition_status(composition);
    return result;
}

auto run(js::Page &page, UiSession &session, examples::Application *app, const Options &options) -> int {
    auto mounted = mount(session.document());
    if (mounted.is_err()) {
        rstd::io::eprintln("UI mount failed with error {}", unsigned(mounted.unwrap_err()));
        return 1;
    }
    auto root = mounted.unwrap();
    try {
        auto composition = cx::require(cx::Composition::create(session, root));
        auto content = page.content();
        if (options.file_chooser && app) {
            auto desktop = app->native().window().desktop();
            content = cx::provide({ host::local_file_chooser.provides(desktop) }, rstd::move(content));
        }
        cx::require(composition.set_content(rstd::move(content)));
        auto code = app ? window(*app, root, composition, options.frames) : smoke(session, composition);
        composition.close();
        return code;
    } catch (const cx::ComposeError &failure) {
        rstd::io::eprintln("composition stage={} operation={}", unsigned(failure.stage), failure.operation.as_str());
        return 1;
    }
}
} // namespace

int main(int argc, char **argv) {
    Options options;
    if (!parse_args(argc, argv, options)) {
        rstd::io::eprintln("vui-js-run [--smoke | --frames N] [--file-chooser] <page.jsx|page.tsx|page.vjs>");
        return 2;
    }
    auto loaded = options.file_chooser ? js::Page::load_with(options.path->as_path(), { host::file_chooser_module() })
                                     : js::Page::load(options.path->as_path());
    if (loaded.is_err()) {
        rstd::io::eprintln("{} {}", options.path->as_path(), loaded.unwrap_err());
        return 1;
    }
    auto page = loaded.unwrap();
    int code = 1;
    if (options.smoke) {
        UiSession session;
        code = run(page, session, nullptr, options);
    } else {
        examples::Application app;
        if (app.open("Vui Compose", width, height))
            code = run(page, app.session, &app, options);
    }
    page.close();
    auto failure = page.take_cleanup_error();
    if (!failure.is_empty()) {
        rstd::io::eprintln("page cleanup failed {}", failure.as_str());
        return 1;
    }
    return code;
}
