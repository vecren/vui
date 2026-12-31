module vui.examples.gallery;
import :portal_state;
#if defined(__linux__)
import :portal_preview;
#endif
import vui.host;
import vui.host.desktop_compose;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vui;
using namespace vui::host;

namespace examples::gallery::detail {
void PortalPanel::stop_session(Area area) {
    auto &slot = item(area);
    slot.request.close();
    slot.active = false;
    if (area == Area::Location)
        location = None();
    if (area == Area::Idle)
        inhibition = None();
#if defined(__linux__)
    if (area == Area::Share) {
        preview.stop();
        sharing = None();
    }
#endif
}

void PortalPanel::cancel(Area area) {
    auto &slot = item(area);
    if (!slot.cancellable && !slot.active)
        return;
    const auto session = slot.active;
    if (area == Area::Files && picker)
        picker->cancel();
    stop_session(area);
    slot.show(session ? "Stopped"_Str : "Cancelled"_Str);
}

void PortalPanel::stop_tab() {
    for (Area area : { Area::Files, Area::Open, Area::Links, Area::Menu, Area::Shot, Area::Share, Area::Idle, Area::Location, Area::Account, Area::Devices, Area::Launcher })
        cancel(area);
    auto &look = item(Area::Appearance);
    if (look.request) {
        look.request.close();
        look.active = false;
        look.show(String::make());
    }
}

void PortalPanel::finish(Area area, DesktopResult result) {
    stop_session(area);
    item(area).show(result ? "Session ended"_Str : portal_error(result.unwrap_err()));
}

void PortalPanel::observe(Area area, DesktopSession &session) {
    item(area).request = session.finished().then([this, area](DesktopResult result) {
        finish(area, rstd::move(result));
    });
}

void PortalPanel::read_location() {
    auto next = location->next();
    auto update = [this](DesktopOutcome<Option<LocationFix>> value) {
        if (!value) {
            finish(Area::Location, Err(value.unwrap_err()));
            return;
        }
        if (!*value) {
            finish(Area::Location, Ok(empty {}));
            return;
        }
        const auto &fix = **value;
        auto text = rstd::format("{:.5}, {:.5}", fix.latitude, fix.longitude);
        if (fix.accuracy)
            text.push_str(rstd::format("  ± {:.0} m", *fix.accuracy).as_str());
        if (fix.altitude)
            text.push_str(rstd::format("  ·  {:.0} m altitude", *fix.altitude).as_str());
        item(Area::Location).show(rstd::move(text));
        read_location();
    };
    if (auto ready = next.take_result())
        update(rstd::move(*ready));
    else
        item(Area::Location).request = rstd::move(next).then(rstd::move(update));
}

void PortalPanel::inhibit(unsigned flags) {
    item(Area::Idle).accept(desktop.inhibit(flags, "Vui Gallery demonstration"_Str), [this](DesktopSession session) {
        inhibition = Some(rstd::move(session));
        auto &slot = item(Area::Idle);
        slot.active = true;
        slot.show("Inhibition active"_Str);
        observe(Area::Idle, *inhibition);
    });
}

#if defined(__linux__)
void PortalPanel::share(unsigned source) {
    item(Area::Share).accept(desktop.screen_cast({ source }), [this](ScreenCastSession cast) {
        auto &slot = item(Area::Share);
        if (!preview.start(cast)) {
            slot.show("Cannot launch the GStreamer preview"_Str);
            return;
        }
        sharing = Some(rstd::move(cast.session));
        slot.active = true;
        slot.show(rstd::format("PipeWire node {} · Preview requested", cast.streams.as_slice()[usize()].node));
        observe(Area::Share, *sharing);
    });
}
#endif

void PortalPanel::capture(bool interactive) {
    item(Area::Shot).accept(desktop.screenshot(interactive), [this](String uri) {
        screenshot.set(uri.clone()).unwrap();
        item(Area::Shot).show(rstd::move(uri));
    });
}

void PortalPanel::account() {
    item(Area::Account).accept(desktop.account("Show your profile in Vui Gallery"_Str), [this](DesktopAccount user) {
        auto profile = rstd::format("{} · {}", user.name, user.id);
        if (!user.image.is_empty()) {
            profile.push('\n');
            profile.push_str(user.image.as_str());
        }
        item(Area::Account).show(rstd::move(profile));
    });
}

void PortalPanel::watch_appearance() {
    auto &slot = item(Area::Appearance);
    slot.show("Waiting for desktop…"_Str, true);
    auto watch = desktop.watch_appearance([this](const DesktopAppearanceResult &result) {
        auto &slot = item(Area::Appearance);
        slot.active = result.is_ok();
        if (!result) {
            slot.show(portal_error(result.as_ref().unwrap_err()));
            return;
        }
        auto text = result->color_scheme == DesktopColorScheme::Dark    ? "Dark"_Str
                    : result->color_scheme == DesktopColorScheme::Light ? "Light"_Str
                                                                        : "No preference"_Str;
        if (result->accent_rgb)
            text.push_str(rstd::format("  ·  #{:06x}", *result->accent_rgb).as_str());
        if (result->high_contrast)
            text.push_str(*result->high_contrast ? "  ·  High contrast"_str : "  ·  Normal contrast"_str);
        slot.show(rstd::move(text));
    });
    if (watch)
        slot.request = rstd::move(*watch);
    else
        slot.show(portal_error(watch.unwrap_err()));
}

auto PortalPanel::menu(Point point) -> bool {
    auto &slot = item(Area::Menu);
    if (slot.cancellable)
        return true;
    NativeMenu menu;
    menu.items.push({ 1, "Choose files…"_Str });
    if (capabilities.notifications)
        menu.items.push({ 2, "Send notification"_Str });
    menu.items.push({});
    menu.items.push({ 3, "File drops"_Str, true, item(Area::Drop).active });
    auto request = desktop.menu(point, rstd::move(menu));
    const bool opened = request.pending();
    slot.accept(rstd::move(request), [this](Serial action) {
        item(Area::Menu).show(action == 1 ? "Choose files"_Str : action == 2 ? "Send notification"_Str
                                                                             : "Toggle drops"_Str);
        if (action == 1)
            choose(FileChooserMode::Open, true);
        if (action == 2)
            notify(0);
        if (action == 3)
            toggle(Area::Drop);
    });
    return opened;
}

void PortalPanel::handle(const DesktopEvent &event) {
    if (event.is_TrayAction()) {
        auto id = event.as_TrayAction().action;
        item(Area::Tray).show(id == 1 ? "Notification requested"_Str : "Tray icon activated"_Str);
        if (id == 1)
            notify(0);
        if (id == 2)
            toggle(Area::Tray);
    } else if (event.is_Shortcut()) {
        item(Area::Shortcut).show(rstd::format("{} · Pressed", trigger));
#if defined(__linux__)
    } else if (event.is_ShortcutReleased()) {
        item(Area::Shortcut).show(rstd::format("{} · Released", trigger));
    } else if (event.is_ShortcutBinding()) {
        trigger = event.as_ShortcutBinding().trigger.clone();
        item(Area::Shortcut).show(rstd::format("Binding · {}", trigger));
    } else if (event.is_NotificationAction()) {
        auto &e = event.as_NotificationAction();
        if (!e.activation_token.is_empty())
            (void)window.request_activation(e.activation_token.as_str());
        item(Area::Notice)
            .show(e.reply         ? rstd::format("Reply · {}", *e.reply)
                  : e.action == 1 ? "Notification opened"_Str
                                  : "Acknowledged"_Str);
#endif
    } else if (event.is_Service()) {
        auto &e = event.as_Service();
        completed(e.service, e.result);
    }
}

void PortalPanel::completed(DesktopService service, const DesktopResult &result) {
    auto &slot = service_item(service);
    if (service == DesktopService::Tray || service == DesktopService::Shortcut)
        slot.active = result.is_ok();
    if (!result) {
        slot.show(portal_error(result.as_ref().unwrap_err()));
        return;
    }
    if (service == DesktopService::NotificationRemoval) {
        slot.active = false;
        slot.show("Notification removed"_Str);
    } else if (service == DesktopService::Notification) {
        slot.active = true;
        slot.show("Accepted by desktop"_Str);
    } else if (service == DesktopService::Tray)
        slot.show("Tray icon registered"_Str);
    else
        slot.show(trigger.is_empty() ? "Shortcut registered"_Str : rstd::format("Binding · {}", trigger));
}
}
