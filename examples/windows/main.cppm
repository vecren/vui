export module vui.examples.windows;
import vui.examples;
import vui.compose;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vui;
using namespace vui::host;
namespace cx = vui::compose;
namespace theme = examples::theme;

namespace {
auto open_window(WindowGroup &windows) -> bool;

struct View {
    WindowId id;
    Serial request {};
    Application *app {};
    Option<cx::Composition> composition;

    auto menu(Point position) -> bool {
        NativeMenu commands;
        commands.items.push({ 1, "New window"_Str });
        commands.items.push({});
        commands.items.push({ 2, "Close this window"_Str });
        commands.items.push({ 3, "Close all windows"_Str });
        return app->window().show_native_menu(++request, position, commands).is_ok();
    }
    auto content(WindowGroup &windows) -> cx::Element {
        auto heading = rstd::format("Window {}", id.value);
        auto create = cx::button(theme::button_label("New window"_str, theme::surface), [&windows] {
            (void)open_window(windows);
        },
                                 theme::button_style(true));
        auto panel = cx::column(
            { .modifier = cx::Modifier {}.width(cx::Fill).height(cx::Fill).padding(28), .gap = 14 },
            { theme::label(heading.as_str(), 28, theme::ink, true),
              theme::label("Right-click near an edge to open the menu."_str, 15, theme::muted),
              rstd::move(create).modifier(cx::Modifier {}.size(142, 40)) });
        return cx::on_context_menu(rstd::move(panel), [this](const cx::ContextMenuRequest &event) {
            return menu(event.position);
        });
    }
};

auto open_window(WindowGroup &windows) -> bool {
    auto storage = Box<View>::make();
    auto view = &*storage;
    auto hooks = callback_hooks(
        [view, &windows](const HostEvents &events) -> Result<empty, UiError> {
            for (const auto &event : events.desktop) {
                if (!event.is_MenuAction())
                    continue;
                switch (event.as_MenuAction().action) {
                case 1:
                    (void)open_window(windows);
                    break;
                case 2:
                    windows.request_close(view->id);
                    break;
                case 3:
                    windows.request_close_all();
                    break;
                }
            }
            auto &ui = view->app->session().document();
            auto size = events.surface.logical_size;
            ui.set_layout(ui.root().unwrap(), LayoutStyleBuilder {}.width(size.width).height(size.height).build()).unwrap();
            return Ok(empty {});
        },
        [view](const AdvanceResult &) {
            return examples::composition_status(*view->composition);
        },
        [](const FrameEvent &) -> Result<empty, UiError> {
            return Ok(empty {});
        },
        [owner = rstd::move(storage)]() mutable {
            owner->composition->close();
            return true;
        });
    auto opened = windows.open({ .title = "Vui windows", .width = 430, .height = 210, .validation = false }, rstd::move(hooks));
    if (!opened) {
        examples::report_error(opened.unwrap_err().message());
        return false;
    }
    view->id = *opened;
    view->app = windows.get(view->id);
    auto &session = view->app->session();
    auto &ui = session.document();
    auto service = Box<vectext::SystemTextService>::make();
    ui.set_text_service(Box<TextService>::from_raw(rstd::move(service).into_raw().template cast<TextService>())).unwrap();
    auto root = ui.create<Stack>(examples::block(430, 210, view->id.value % 2 ? theme::canvas : theme::tint)).unwrap();
    ui.mount(root).unwrap();
    view->composition = Some(cx::Composition::create(session, root).unwrap());
    view->composition->set_content([view, &windows](cx::CompositionContext &) {
                         return view->content(windows);
                     })
        .unwrap();
    return true;
}
}

int main(int argc, char **argv) {
    init_process(argc, argv);
    WindowGroup windows;
    if (!open_window(windows) || !open_window(windows))
        return 1;
    bool ok = true;
    auto run = windows.run([&](WindowId id, const WindowResult &result) {
        if (!result) {
            rstd::io::eprintln("Window {} failed at stage {}", id.value, unsigned(result.as_ref().unwrap_err().stage));
            ok = false;
        }
    });
    return run && ok ? 0 : 1;
}
