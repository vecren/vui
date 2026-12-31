module vui.host.menu;
import vui.host;
import vui.compose;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::host {
namespace cx = vui::compose;
using rstd::rc::make_rc;

WindowMenu::WindowMenu(state::Graph &graph)
    : state_(make_rc<state::Cell<Presentation>>(graph.cell(Presentation {}).unwrap())) {}

auto WindowMenu::show(Window &window, Serial request, Point position, NativeMenu menu) -> DesktopResult {
    auto open = state::read(value());
    if (!open)
        return Err(DesktopPortalError::Unavailable);
    if (open->value().popup)
        return Err(DesktopPortalError::Busy);
    auto shown = window.show_native_menu(request, position, menu);
    if (shown || shown.as_ref().unwrap_err() != DesktopPortalError::Unsupported)
        return shown;
    auto popup = make_rc<Popup>(Popup { request, position, rstd::move(menu) });
    if (!state_.get()->set(Presentation { rstd::move(popup) }))
        return Err(DesktopPortalError::Failed);
    return Ok(empty {});
}

auto WindowMenu::overlay(const Presentation &presentation, cx::Action<void(DesktopEvent)> dispatch) const -> cx::Element {
    auto popup = presentation.popup;
    if (!popup)
        return cx::Stack {}.style(NodeStyleBuilder {}.hit_self(false).build());
    auto finish = [state = state_, popup, dispatch](Serial action) mutable {
        auto current = state::read(state->value());
        if (current && current->value().popup.get() == popup.get() && state.get()->set(Presentation {}))
            dispatch(DesktopEvent::MenuAction(popup->request, action));
    };
    constexpr Color ink { .1, .1, .12, 1 }, muted { .47, .47, .5, 1 }, surface { .98, .98, .99, 1 };
    ButtonStyle style { surface, { .66, .78, .97, 1 }, { .81, .87, .98, 1 }, 4, Some(Color { .88, .92, 1, 1 }) };
    Vec<cx::Element> rows;
    cx::PopupOptions options;
    options.backdrop = { 0, 0, 0, 0 };
    options.content_insets = { 4, 4, 4, 4 };
    options.point_placement = Some(cx::PopupPointPlacement { popup->position });
    for (const auto &item : popup->menu.items) {
        if (!item.id) {
            rows.push(cx::Stack {}.modifier(cx::Modifier {}.width(cx::Fill).height(1).background({ .82, .82, .84, 1 })));
            continue;
        }
        cx::NodeRef node;
        if (item.enabled && !options.initial_focus)
            options.initial_focus = Some(cx::NodeRef(node));
        auto color = item.enabled ? ink : muted;
        auto mark = cx::text(item.checked ? "✓"_str : ""_str).color(color).modifier(cx::Modifier {}.width(18));
        auto title = cx::text(item.label.as_str()).color(color).format(TextFormatBuilder {}.wrap(TextWrap::None).build());
        auto content = cx::row({ .align = cx::Align::Center }, { rstd::move(mark), rstd::move(title) })
                           .hit_test_visible(false)
                           .modifier(cx::Modifier {}.padding(6));
        auto control = cx::button(rstd::move(content), [finish, id = item.id]() mutable {
                           finish(id);
                       },
                                  style)
                           .style(NodeStyleBuilder {}.enabled(item.enabled).build())
                           .modifier(cx::Modifier {}.width(cx::Fill).height(32))
                           .reference(node);
        rows.push(cx::menu_item(rstd::move(control), item.label.clone()));
    }
    auto column = cx::column({ .modifier = cx::Modifier {}.width(cx::Fill).padding(4) }, rstd::move(rows));
    auto panel = cx::scroll_view(rstd::move(column)).style(NodeStyleBuilder {}.background(surface).radius(6).build()).modifier(cx::Modifier {}.width({ .min = 120, .max = 360, .prefer = cx::MaxContent }).height({ .max = 384 }));
    return cx::popup(cx::menu_navigation(rstd::move(panel)), [finish](PopupCloseReason) mutable {
        finish(0);
    },
                     rstd::move(options));
}
} // namespace vui::host
