module vui.examples.gallery:portals;
import :style;
import :choices;
import :portal_state;
#if defined(__linux__)
import :portal_preview;
#endif
import vui.compose;
import vui.host;
import vui.host.desktop_compose;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vui;
using namespace vui::host;
namespace examples::gallery::detail {
namespace {
using Panel = cx::Borrowed<PortalPanel>;

auto note(ref<str> text, Color color = muted) -> cx::Element {
    return cx::text(text)
        .color(color)
        .format(TextFormatBuilder {}.family("Noto Sans"_str).size(13).wrap(TextWrap::WordOrCharacter).build())
        .hit_test_visible(false)
        .modifier(cx::Modifier {}.width(cx::Fill));
}

auto entry(const TextEdit &edit, ref<str> name) -> cx::Element {
    TextFieldStyle appearance;
    appearance.format = text_format(14);
    appearance.text = foreground;
    appearance.caret = foreground;
    appearance.selection = white(.22f);
    return cx::basic_text_field(edit, { .appearance = appearance, .semantic_label = String::make(name) })
        .modifier(cx::Modifier {}.width(cx::Fill).height(38).background(field_surface, 7).padding(8));
}
auto command(ref<str> name, auto click, bool selected = false, bool enabled = true, bool primary = false) -> cx::Element {
    const auto color = !enabled ? muted : primary ? on_accent
                                      : selected  ? accent
                                                  : foreground;
    auto title = button_label(name, color).modifier(cx::Modifier {}.padding(Insets { 15, 0, 15, 0 }));
    return finished_button(rstd::move(title), rstd::move(click), enabled && primary ? primary_style() : button_style(selected), enabled)
        .style(NodeStyleBuilder {}.enabled(enabled).build())
        .modifier(cx::Modifier {}.height(36));
}

auto strip(Vec<cx::Element> controls) -> cx::Element {
    return cx::flow_row(rstd::move(controls), { .column_spacing = 10, .row_spacing = 10 })
        .modifier(cx::Modifier {}.width(cx::Fill));
}

auto strip(initializer_list<cx::Element> controls) -> cx::Element {
    return strip(cx::elements(controls));
}

auto card(Panel panel, Area area, ref<str> title, const PortalStatus &status, Vec<cx::Element> body, Option<cx::Element> tools = {}, Scalar width = 0) -> cx::Element {
    Vec<cx::Element> lines;
    auto heading = label(title, 17, foreground, true);
    if (tools && width >= 350) {
        lines.push(split(rstd::move(heading), rstd::move(*tools)));
    } else {
        lines.push(rstd::move(heading));
        if (tools)
            lines.push(rstd::move(*tools));
    }
    for (auto &child : body)
        lines.push(rstd::move(child));
    if (!status.text.is_empty())
        lines.push(note(status.text.as_str(), status.active ? accent : foreground));
    if (status.cancellable)
        lines.push(command("Cancel request"_str, [panel, area] {
            panel->cancel(area);
        }));
    Scalar minimum {};
    switch (area) {
    case Area::Files:
    case Area::Open:
        minimum = 148;
        break;
    case Area::Drop:
    case Area::Links:
        minimum = 246;
        break;
    case Area::Shortcut:
    case Area::Menu:
    case Area::Tray:
    case Area::Appearance:
        minimum = 190;
        break;
    case Area::Shot:
    case Area::Idle:
        minimum = 214;
        break;
    case Area::Account:
    case Area::Launcher:
        minimum = 170;
        break;
    default:
        break;
    }
    return panel_column(rstd::move(lines), 16, minimum);
}
[[vui::compose]]
auto file_group(Panel p, Scalar w) -> cx::Element {
    auto files = cx::snapshot(p->item(Area::Files).status.value());
    auto open = cx::snapshot(p->item(Area::Open).status.value());
    auto drop = cx::snapshot(p->item(Area::Drop).status.value());
    auto links = cx::snapshot(p->item(Area::Links).status.value());
    auto selected = cx::snapshot(p->selection.value());
    auto modal = cx::read(p->modal.value());
    const bool ready = !files.value().pending;
    Option<cx::Element> mode;
    if (p->capabilities.non_modal_chooser) {
        auto toggle = [p, modal](ref<str> name, bool value) {
            return command(name, [p, value] {
                p->modal.set(value).unwrap();
            },
                           modal == value);
        };
        mode = Some(cx::row({ .gap = 4 }, { toggle("Modal"_str, true), toggle("Non-modal"_str, false) }));
    }
    auto actions = strip({ command("Open file"_str, [p] {
                               p->choose(FileChooserMode::Open);
                           },
                                   false,
                                   ready,
                                   true),
                           command("Open multiple"_str, [p] {
                               p->choose(FileChooserMode::Open, true);
                           },
                                   false,
                                   ready),
                           command("Folder"_str, [p] {
                               p->choose(FileChooserMode::Directory);
                           },
                                   false,
                                   ready),
                           command("Save as…"_str, [p] {
                               p->choose(FileChooserMode::Save);
                           },
                                   false,
                                   ready) });
    auto chooser = card(p, Area::Files, "File chooser"_str, files.value(), cx::elements({ rstd::move(actions) }), rstd::move(mode), w);
    bool have = !selected.value().is_empty() && !open.value().pending;
    Vec<cx::Element> file_actions;
    file_actions.push(command("Open"_str, [p] {
        p->open_selected(false, false);
    },
                              false,
                              have));
    file_actions.push(command("Reveal"_str, [p] {
        p->open_selected(true, false);
    },
                              false,
                              have));
    if (p->capabilities.print_pdf_file)
        file_actions.push(command("Print PDF…"_str, [p] {
            p->open_selected(false, true);
        },
                                  false,
                                  have && !p->directory));
    auto picked = card(p, Area::Open, "Selected item"_str, open.value(), cx::elements({ selected.value().is_empty() ? note("Choose a local file or enable file drops below."_str) : cx::row({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = 12, .align = cx::Align::Center }, { icon(Glyph::File, accent), cx::row_item({ .weight = 1 }, note(selected.value().as_str(), foreground)) }), strip(rstd::move(file_actions)) }));
    Vec<cx::Element> uri_actions;
    uri_actions.push(command("Open link"_str, [p] {
        p->external(false);
    },
                             false,
                             !links.value().pending));
    if (p->capabilities.choose_application)
        uri_actions.push(command("Choose app…"_str, [p] {
            p->external(true);
        },
                                 false,
                                 !links.value().pending));
    auto urls = card(p, Area::Links, "Open URI"_str, links.value(), cx::elements({ label("Address"_str, 13, muted), entry(p->url, "Address"_str), strip(rstd::move(uri_actions)) }));
    auto drops = card(p,
                      Area::Drop,
                      "Drag and drop"_str,
                      drop.value(),
                      cx::elements({ cx::column({ .modifier = cx::Modifier {}.width(cx::Fill).height(102).background(field_surface, 9), .gap = 8, .arrangement = MainAxisArrangement::Center, .align = cx::Align::Center },
                                                { icon(Glyph::Folder, accent), label(drop.value().active ? "Drop files here"_str : "File drops are off"_str, 14, muted) }),
                                     command(
                                         drop.value().active ? "Disable file drops"_str : "Enable file drops"_str,
                                         [p] {
                                             p->toggle(Area::Drop);
                                         },
                                         drop.value().active) }));
    return cx::column({ .gap = panel_gap }, { rstd::move(chooser), rstd::move(picked), panel_pair(w, rstd::move(drops), rstd::move(urls)) });
}

[[vui::compose]]
auto desktop_group(Panel p, Scalar w) -> cx::Element {
    auto notice = cx::snapshot(p->item(Area::Notice).status.value());
    auto tray = cx::snapshot(p->item(Area::Tray).status.value());
    auto shortcut = cx::snapshot(p->item(Area::Shortcut).status.value());
    auto menu = cx::snapshot(p->item(Area::Menu).status.value());
    auto look = cx::snapshot(p->item(Area::Appearance).status.value());
    auto ready = !notice.value().pending;
    Vec<cx::Element> notification_body;
    if (p->capabilities.notifications) {
        notification_body.push(entry(p->body, "Message"_str));
        Vec<cx::Element> actions;
        actions.push(command("Send"_str, [p] {
            p->notify(0);
        },
                             false,
                             ready));
        if (p->capabilities.notification_actions) {
            actions.push(command("With icon"_str, [p] {
                p->notify(1);
            },
                                 false,
                                 ready));
            actions.push(command("Actions"_str, [p] {
                p->notify(2);
            },
                                 false,
                                 ready));
            actions.push(command("Text reply"_str, [p] {
                p->notify(3);
            },
                                 false,
                                 ready));
        }
        notification_body.push(strip(rstd::move(actions)));
        if (p->capabilities.notification_removal)
            notification_body.push(command("Withdraw notification"_str, [p] {
                p->service(DesktopService::NotificationRemoval, p->runtime.remove_notification(1));
            },
                                           false,
                                           ready && notice.value().active));
    } else {
        notification_body.push(note("Run Gallery from its application bundle to enable notifications."_str));
    }
    auto notifications = card(p, Area::Notice, "Notifications"_str, notice.value(), rstd::move(notification_body));
    Vec<cx::Element> shortcut_actions;
    shortcut_actions.push(command(shortcut.value().active ? "Unregister"_str : "Register"_str, [p] {
        p->toggle(Area::Shortcut);
    },
                                  shortcut.value().active,
                                  !shortcut.value().pending));
#if defined(__linux__)
    if (p->capabilities.shortcut_configuration)
        shortcut_actions.push(command("Configure…"_str, [p] {
            p->service(DesktopService::ShortcutConfiguration, p->runtime.configure_shortcut(2));
        },
                                      false,
                                      shortcut.value().active && !shortcut.value().pending));
#endif
    auto keys = card(p, Area::Shortcut, "Global shortcut"_str, shortcut.value(), cx::elements({ note("Request Ctrl + Shift + G. Your desktop can assign a different key."_str), strip(rstd::move(shortcut_actions)) }));
    auto tray_icon = card(p,
                          Area::Tray,
                          "System tray"_str,
                          tray.value(),
                          cx::elements({ command(
                              tray.value().active ? "Remove tray icon"_str : "Show tray icon"_str,
                              [p] {
                                  p->toggle(Area::Tray);
                              },
                              tray.value().active,
                              !tray.value().pending) }));
    auto context = cx::on_context_menu(
        card(p,
             Area::Menu,
             "Window menu"_str,
             menu.value(),
             cx::elements({ cx::column({ .modifier = cx::Modifier {}.width(cx::Fill).height(98).background(field_surface, 9), .gap = 8, .arrangement = MainAxisArrangement::Center, .align = cx::Align::Center },
                                       { icon(Glyph::Mouse, muted), label("Right-click here to open the menu"_str, 13, muted) }) })),
        [p](const cx::ContextMenuRequest &event) {
            return p->menu(event.position);
        });
    auto appearance = card(p,
                           Area::Appearance,
                           "System appearance"_str,
                           look.value(),
                           cx::elements({ note(p->environment().as_str()),
                                          command(
                                              look.value().active ? "Watching for changes"_str : "Watch appearance"_str,
                                              [p] {
                                                  p->watch_appearance();
                                              },
                                              look.value().active,
                                              !look.value().active && !look.value().pending) }));
    return cx::column({ .gap = panel_gap }, { rstd::move(notifications), panel_pair(w, rstd::move(keys), rstd::move(context)), panel_pair(w, rstd::move(tray_icon), rstd::move(appearance)) });
}

[[vui::compose]]
auto capture_group(Panel p, Scalar w) -> cx::Element {
    auto shot = cx::snapshot(p->item(Area::Shot).status.value());
    auto idle = cx::snapshot(p->item(Area::Idle).status.value());
    auto flags = cx::read(p->idle.value());
    Vec<cx::Element> content;
#if defined(__linux__)
    auto share = cx::snapshot(p->item(Area::Share).status.value());
    auto source = cx::read(p->source.value());
    if (share.value().active && !share.value().pending) {
        cx::launched_effect({}, [p]() -> coro<void> {
            while (p->preview.running())
                co_await rstd::async::sleep(rstd::time::Duration::from_millis(u64(400)));
            p->cancel(Area::Share);
        });
    }
    auto cast = card(p,
                     Area::Share,
                     "Screen sharing"_str,
                     share.value(),
                     cx::elements({ cx::row({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = 12, .align = cx::Align::Center },
                                            { icon(Glyph::Screen, accent), cx::row_item({ .weight = 1 }, note("Open a live PipeWire preview with GStreamer. No recording is saved."_str)) }),
                                    strip(
                                        { command(
                                              "Display"_str,
                                              [p] {
                                                  p->source.set(1u).unwrap();
                                              },
                                              source == 1),
                                          command(
                                              "Window"_str,
                                              [p] {
                                                  p->source.set(2u).unwrap();
                                              },
                                              source == 2),
                                          command(
                                              "Either"_str,
                                              [p] {
                                                  p->source.set(3u).unwrap();
                                              },
                                              source == 3) }),
                                    command(
                                        share.value().active ? "Stop sharing"_str : "Share and preview…"_str,
                                        [p, source] {
                                            if (p->item(Area::Share).active)
                                                p->cancel(Area::Share);
                                            else
                                                p->share(source);
                                        },
                                        share.value().active,
                                        !share.value().pending) }));
    if (p->capabilities.screen_cast)
        content.push(rstd::move(cast));
#endif
    auto saved = cx::snapshot(p->screenshot.value());
    const bool ready = !shot.value().pending;
    Vec<cx::Element> modes;
    if (p->capabilities.interactive_screenshot)
        modes.push(command("Interactive…"_str, [p] {
            p->capture(true);
        },
                           false,
                           ready));
    if (p->capabilities.screenshot) {
        const auto name = p->window.backend() == WindowBackend::Win32   ? "Capture all displays"_str
                          : p->window.backend() == WindowBackend::Cocoa ? "Capture this display"_str
                                                                        : "Screen"_str;
        modes.push(command(name, [p] {
            p->capture(false);
        },
                           false,
                           ready));
    }
    const auto has_capture = !modes.is_empty();
    Vec<cx::Element> actions;
    if (has_capture)
        actions.push(strip(rstd::move(modes)));
    if (!saved.value().is_empty())
        actions.push(command("Open last screenshot"_str, [p] {
            p->open_screenshot();
        },
                             false,
                             ready));
    auto screenshots = card(p, Area::Shot, "Screenshot"_str, shot.value(), rstd::move(actions));
    Vec<cx::Element> requests;
    auto add_inhibition = [&](ref<str> name, unsigned flag) {
        if (p->capabilities.inhibit_flags & flag)
            requests.push(command(name, [p, flag] {
                p->idle.set(flag).unwrap();
            },
                                  flags == flag,
                                  !idle.value().pending && !idle.value().active));
    };
    add_inhibition("Idle"_str, DesktopInhibit::Idle);
    add_inhibition("Suspend"_str, DesktopInhibit::Suspend);
    add_inhibition("Log out"_str, DesktopInhibit::Logout);
    add_inhibition("Switch user"_str, DesktopInhibit::SwitchUser);
    auto toggle = command(idle.value().active ? "Release inhibition"_str : "Request inhibition"_str, [p, flags] {
        if (p->item(Area::Idle).active)
            p->cancel(Area::Idle);
        else
            p->inhibit(flags);
    },
                          idle.value().active,
                          !idle.value().pending);
    auto inhibit = card(p, Area::Idle, "Inhibit"_str, idle.value(), cx::elements({ strip(rstd::move(requests)), rstd::move(toggle) }));
    if (has_capture && p->capabilities.inhibit_flags)
        content.push(panel_pair(w, rstd::move(screenshots), rstd::move(inhibit)));
    else if (has_capture)
        content.push(rstd::move(screenshots));
    else if (p->capabilities.inhibit_flags)
        content.push(rstd::move(inhibit));
    return cx::column({ .gap = panel_gap }, rstd::move(content));
}

[[vui::compose]]
auto access_group(Panel p, Scalar w) -> cx::Element {
    auto location = cx::snapshot(p->item(Area::Location).status.value());
    auto account = cx::snapshot(p->item(Area::Account).status.value());
    auto devices = cx::snapshot(p->item(Area::Devices).status.value());
    Vec<cx::Element> content;
    auto accuracy = cx::read(p->precision.value());
    if (p->capabilities.location) {
        constexpr ref<str> names[] { "None"_str, "Country"_str, "City"_str, "Neighborhood"_str, "Street"_str, "Exact"_str };
        Vec<ChoiceItem> options;
        for (unsigned i = 1; i < 6; ++i)
            options.push({ names[i], [p, i] {
                              p->precision.set(i).unwrap();
                          },
                           true,
                           i == accuracy });
        auto accuracy_field = select_menu("Accuracy"_str, names[accuracy], rstd::move(options));
        auto distance = cx::column({ .gap = 6 }, { label("Distance (m)"_str, 13, muted), entry(p->distance, "Distance in meters"_str) });
        auto interval = cx::column({ .gap = 6 }, { label("Interval (s)"_str, 13, muted), entry(p->seconds, "Interval in seconds"_str) });
        auto fields = cx::row({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = 12, .align = cx::Align::End },
                              { cx::row_item({ .weight = 1 }, rstd::move(distance)), cx::row_item({ .weight = 1 }, rstd::move(interval)) });
        auto inputs = w >= 540 ? cx::row({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = 16, .align = cx::Align::End },
                                         { rstd::move(accuracy_field), cx::row_item({ .weight = 1 }, rstd::move(fields)) })
                               : cx::column({ .gap = 12 }, { rstd::move(accuracy_field), rstd::move(fields) });
        auto toggle = command(location.value().active ? "Stop location"_str : "Request location…"_str, [p] {
            if (p->item(Area::Location).active)
                p->cancel(Area::Location);
            else
                p->locate();
        },
                              location.value().active,
                              !location.value().pending);
        content.push(card(p, Area::Location, "Location"_str, location.value(), cx::elements({ rstd::move(inputs), rstd::move(toggle) })));
    }
    auto user = card(p,
                     Area::Account,
                     "Account"_str,
                     account.value(),
                     cx::elements({ command(
                         "Request account details…"_str,
                         [p] {
                             p->account();
                         },
                         false,
                         !account.value().pending) }));
#if defined(__linux__)
    auto launcher = cx::snapshot(p->item(Area::Launcher).status.value());
    auto app = card(p,
                    Area::Launcher,
                    "Web launcher"_str,
                    launcher.value(),
                    cx::elements({ note("Add a launcher for the Vui GitHub project to the applications menu."_str),
                                   strip(
                                       { command(
                                             "Install…"_str,
                                             [p] {
                                                 p->item(Area::Launcher).send(p->desktop.install_launcher("Vui on GitHub"_Str, gallery_icon(), "org.vecren.gallery.vui.desktop"_Str, "[Desktop Entry]\nType=Application\nExec=xdg-open https://github.com/vecren/vui\nTerminal=false\n"_Str, "https://github.com/vecren/vui"_Str));
                                             },
                                             false,
                                             !launcher.value().pending),
                                         command(
                                             "Uninstall"_str,
                                             [p] {
                                                 p->item(Area::Launcher).send(p->desktop.uninstall_launcher("org.vecren.gallery.vui.desktop"_Str));
                                             },
                                             false,
                                             !launcher.value().pending) }) }));
    if (p->capabilities.web_launcher) {
        if (p->capabilities.account)
            content.push(panel_pair(w, rstd::move(user), rstd::move(app)));
        else
            content.push(rstd::move(app));
    }
#endif
    if (p->capabilities.account && !p->capabilities.web_launcher)
        content.push(rstd::move(user));
    Vec<cx::Element> buttons;
    auto add_device = [&](ref<str> name, DesktopDevice device) {
        buttons.push(command(name, [p, device] {
            p->item(Area::Devices).send(p->desktop.request_access(device));
        },
                             false,
                             !devices.value().pending));
    };
    if (p->capabilities.camera)
        add_device("Camera"_str, DesktopDevice::Camera);
    if (p->capabilities.microphone)
        add_device("Microphone"_str, DesktopDevice::Microphone);
    if (p->capabilities.speakers)
        add_device("Speakers"_str, DesktopDevice::Speakers);
    if (!buttons.is_empty()) {
        Vec<cx::Element> body;
#if defined(__linux__)
        body.push(note("Microphone and speaker requests use the legacy Device portal."_str));
#endif
        body.push(strip(rstd::move(buttons)));
        content.push(card(p, Area::Devices, "Device access"_str, devices.value(), rstd::move(body)));
    }
#if defined(__APPLE__)
    if (!p->capabilities.location || !p->capabilities.camera || !p->capabilities.microphone)
        content.push(note("Use the Gallery application bundle with location, camera and microphone usage descriptions to request access."_str));
#endif
    return cx::column({ .gap = panel_gap }, rstd::move(content));
}
}
[[vui::compose]]
auto portal_page(rstd::rc::Weak<PortalPanel> weak, PageLayout layout) -> cx::Element {
    auto owner = weak.upgrade();
    if (!owner)
        return cx::fragment();
    auto p = cx::borrow(*owner->get());
    const auto width = layout.width;
    auto tab = cx::read(p->tab.value());
    auto chooser = remember_file_chooser(p->desktop, cx::Key { tab }, [weak](FileChooserResult result) {
        if (auto panel = weak.upgrade())
            panel->get()->chosen(rstd::move(result));
    });
    cx::effect({ tab }, [weak, chooser] {
        if (auto panel = weak.upgrade())
            panel->get()->picker = Some(FileChooserLauncher(chooser));
        return cx::EffectLease([weak] {
            if (auto panel = weak.upgrade()) {
                panel->get()->stop_tab();
                panel->get()->picker = None();
            }
        });
    });
    cx::effect({}, [weak] {
        return cx::EffectLease([weak] {
            if (auto panel = weak.upgrade(); panel && panel->get()->item(Area::Drop).active)
                panel->get()->toggle(Area::Drop);
        });
    });
    constexpr ref<str> labels[] { "Files"_str, "Desktop"_str, "Capture"_str, "Access"_str };
    Vec<cx::Element> buttons;
    for (unsigned i = 0; i < 4; ++i) {
        const auto active = i == tab;
        auto ink = active ? accent : muted;
        auto body = cx::column({ .modifier = cx::Modifier {}.width(cx::Fill), .align = cx::Align::Center, .hit_test_visible = false }, { cx::row({ .modifier = cx::Modifier {}.height(44), .align = cx::Align::Center }, { label(labels[i], width < 320 ? 12 : 14, ink, true) }), cx::native(LayoutKind::Leaf).modifier(cx::Modifier {}.width(cx::Fill).height(2).background(active ? accent : edge)) });
        auto button = finished_button(rstd::move(body), [p, i] {
                          p->tab.set(i).unwrap();
                      },
                                      ButtonStyleBuilder {}.normal(white(0)).focused(white(0)).pressed(pressed_surface).build(),
                                      false)
                          .modifier(cx::Modifier {}.size(rstd::min(Scalar(108), width / 4), 46));
        auto semantics = Button::default_semantics();
        semantics.label = String::make(labels[i]);
        semantics.role = SemanticsRole::Tab;
        semantics.selected = Some(bool(active));
        buttons.push(cx::with_semantics(rstd::move(button), rstd::move(semantics)));
    }
    auto tabs = cx::row({ .modifier = cx::Modifier {}.width(cx::Fill) }, rstd::move(buttons));
    cx::Element page = cx::Stack {};
    if (tab == 0)
        page = file_group(p, width);
    else if (tab == 1)
        page = desktop_group(p, width);
    else if (tab == 2)
        page = capture_group(p, width);
    else
        page = access_group(p, width);
    auto scroll = layout.scroll(rstd::move(page)).key(cx::Key { tab + 1 });
    return cx::column({ .modifier = fill_size(), .gap = panel_gap },
                      { rstd::move(tabs), cx::column_item({ .weight = 1 }, rstd::move(scroll)) });
}
}
