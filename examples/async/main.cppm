export module vui.examples.async;
import vui.examples;
import vui.compose;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vui;
namespace async = rstd::async;
namespace cx = vui::compose;
namespace theme = examples::theme;

namespace {
auto read_header(ref<str> path) -> coro<String> {
    auto opened = async::spawn_blocking([file = rstd::path::PathBuf::from(path)] {
        return async::CompletionSource::open_read(file.as_path());
    });
    if (!opened)
        co_return "Could not schedule open"_Str;
    auto file = co_await opened.unwrap();
    if (!file || !*file)
        co_return "Could not open executable"_Str;
    auto source = file->unwrap();
    auto bytes = co_await async::IoOperation::read_at(source, usize(4), u64(0));
    auto closed = co_await rstd::move(source).release();
    if (!bytes)
        co_return rstd::format("Read failed ({})", bytes.unwrap_err());
    if (!closed)
        co_return rstd::format("Release failed ({})", closed.unwrap_err());
    if (bytes->transferred() != usize(4))
        co_return "Could not read header"_Str;
    auto data = bytes->data();
    co_return rstd::format("{:02x}  {:02x}  {:02x}  {:02x}", data[usize(0)], data[usize(1)], data[usize(2)], data[usize(3)]);
}

[[vui::compose]]
auto Header(ref<str> path) -> cx::Element {
    auto request = cx::state(0u);
    auto status = cx::state("Reading..."_Str);
    cx::launched_effect({ request.get() }, [status, path]() -> coro<void> {
        status.set("Reading..."_Str).unwrap();
        co_await async::sleep(rstd::time::Duration::from_millis(u64(150)));
        auto header = co_await read_header(path);
        rstd::io::println("Executable header  {}", header);
        status.set(rstd::move(header)).unwrap();
    });
    auto text = cx::snapshot(status);
    auto reload = [request] {
        return request.update([](unsigned count) {
            return count + 1;
        });
    };
    auto button = cx::button(theme::button_label("Read again"_str, theme::surface, 14), reload, theme::button_style(true));
    return cx::column(
        { .modifier = cx::Modifier {}.padding(24), .gap = 14 },
        {
            theme::label("Executable header"_str, 16, theme::muted),
            theme::label(text.value().as_str(), 24, theme::ink, true),
            rstd::move(button).modifier(cx::Modifier {}.size(132, 38)),
        });
}
}

int main(int argc, char **argv) {
    unsigned limit {};
    if (!examples::frame_limit(argc, argv, limit))
        return 2;
    examples::Application app;
    if (!app.open("Vui async", 420, 180, false))
        return 1;
    auto &ui = app.session.document();
    auto service = Box<vectext::SystemTextService>::make();
    ui.set_text_service(Box<TextService>::from_raw(rstd::move(service).into_raw().template cast<TextService>())).unwrap();
    auto root = ui.create<Stack>(examples::block(420, 180, theme::canvas)).unwrap();
    ui.mount(root).unwrap();
    auto composition = cx::Composition::create(app.session, root).unwrap();
    auto path = rstd::ffi::CStr::from_ptr(argv[0]).to_str().unwrap();
    auto content = [path](cx::CompositionContext &) {
        return Header(path);
    };
    composition.set_content(content).unwrap();
    auto resize = [&](const SurfaceInfo &surface) {
        ui.set_layout(root, LayoutStyleBuilder {}.width(surface.logical_size.width).height(surface.logical_size.height).build()).unwrap();
    };
    auto check = [&](const AdvanceResult &) {
        return examples::composition_status(composition);
    };
    return app.run(limit, resize, check, [] {}, false);
}
