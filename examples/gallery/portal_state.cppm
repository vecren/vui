module vui.examples.gallery:portal_state;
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
enum class Area {
    Files,
    Open,
    Links,
    Drop,
    Notice,
    Tray,
    Shortcut,
    Menu,
    Appearance,
    Shot,
    Share,
    Idle,
    Location,
    Account,
    Devices,
    Launcher,
    Count
};

struct PortalStatus {
    String text = String::make();
    bool active {}, pending {}, cancellable {};
    auto operator==(const PortalStatus &) const -> bool = default;
};

auto portal_error(DesktopPortalError error) -> String {
    switch (error) {
    case DesktopPortalError::Unavailable:
        return "Desktop service unavailable"_Str;
    case DesktopPortalError::Unsupported:
        return "Unsupported by this desktop"_Str;
    case DesktopPortalError::InvalidArgument:
        return "Invalid request or file"_Str;
    case DesktopPortalError::Busy:
        return "Already in use"_Str;
    case DesktopPortalError::Cancelled:
        return "Cancelled"_Str;
    case DesktopPortalError::Failed:
        return "Request failed"_Str;
    }
    return "Unknown error"_Str;
}

#if defined(__linux__)
auto gallery_icon() -> Vec<u8> {
    auto svg =
        R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="128" height="128" viewBox="0 0 128 128"><rect width="128" height="128" rx="30" fill="#146b69"/><path d="M28 36L64 96L100 36" stroke="white" stroke-width="16" fill="none"/></svg>)svg"_str;
    Vec<u8> bytes;
    bytes.extend_from_slice(svg.as_bytes());
    return bytes;
}

#endif
struct PortalPanel {
    struct Item {
        state::Cell<PortalStatus> status;
        bool active {}, cancellable {};
        DesktopLease request;
        void show(String text, bool pending = false, bool can_cancel = false) {
            cancellable = can_cancel;
            status.set({ rstd::move(text), active, pending, cancellable }).unwrap();
        }
        void waiting() { show("Waiting for desktop…"_Str, true, true); }

        template <class T>
        void accept(DesktopRequest<T> action, auto success) {
            waiting();
            auto complete = [this, success = rstd::move(success)](DesktopOutcome<T> result) mutable {
                request.close();
                if (result)
                    success(rstd::move(*result));
                else
                    show(portal_error(result.unwrap_err()));
            };
            if (auto ready = action.take_result())
                complete(rstd::move(*ready));
            else
                request = rstd::move(action).then(rstd::move(complete));
        }
        void send(DesktopRequest<empty> action, ref<str> text = "Completed"_str) {
            accept(rstd::move(action), [this, message = String::make(text)](empty) mutable {
                show(rstd::move(message));
            });
        }
    };
    Window &window;
    Desktop desktop;
    DesktopRuntime runtime;
    DesktopCapabilities capabilities;
    Vec<Item> items;
    TextEdit url { TextEdit::create("https://kde.org"_str, { .max_bytes = 2048 }).unwrap() };
    TextEdit body { TextEdit::create("Hello from Vui Gallery"_str, { .max_bytes = 512 }).unwrap() };
    TextEdit distance { TextEdit::create("0"_str, { .max_bytes = 8 }).unwrap() };
    TextEdit seconds { TextEdit::create("10"_str, { .max_bytes = 8 }).unwrap() };
    state::Cell<bool> modal;
    state::Cell<unsigned> precision;
    state::Cell<unsigned> source;
    state::Cell<unsigned> idle;
    state::Cell<unsigned> tab;
    state::Cell<String> selection, screenshot;
    bool pending_directory {}, directory {};
    String trigger = String::make();
#if defined(__linux__)
    PortalPreview preview;
#endif

    Option<FileChooserLauncher> picker;
    Option<DesktopSession> inhibition, sharing;
    Option<LocationSession> location;
    DesktopLease shell;

    PortalPanel(Application &app, state::Graph &graph)
        : window(app.window()), desktop(window.desktop()), runtime(app.desktop_runtime()), capabilities(desktop.capabilities()),
          modal(graph.cell(true).unwrap()), precision(graph.cell(2u).unwrap()),
          source(graph.cell(3u).unwrap()), idle(graph.cell(unsigned(DesktopInhibit::Idle)).unwrap()), tab(graph.cell(0u).unwrap()),
          selection(graph.cell(String::make()).unwrap()), screenshot(graph.cell(String::make()).unwrap()) {
        for (unsigned i = 0; i < unsigned(Area::Count); ++i)
            items.push({ graph.cell(PortalStatus {}).unwrap() });
        shell = runtime.observe([this](const DesktopEvent &event) {
            handle(event);
        });
    }
    ~PortalPanel() {
        shell.close();
        for (auto &slot : items)
            slot.request.close();
    }
    auto item(Area a) -> Item & { return items[usize(unsigned(a))]; }
    void cancel(Area area);
    void stop_tab();
    void stop_session(Area area);
    void finish(Area area, DesktopResult result);
    void observe(Area area, DesktopSession &session);
    void read_location();
    void inhibit(unsigned flags);
    void capture(bool interactive);
    void account();
#if defined(__linux__)
    void share(unsigned source);
#endif
    auto platform_label(bool wide) const -> ref<str> {
        if (window.backend() == WindowBackend::Win32)
            return wide ? "Windows   /   Win32"_str : "Windows"_str;
        if (window.backend() == WindowBackend::Cocoa)
            return wide ? "macOS   /   AppKit"_str : "macOS"_str;
        return wide ? "Linux   /   XDG Desktop Portal"_str : "Linux"_str;
    }
    auto environment() const -> String {
#if defined(__linux__)
        auto backend = window.backend() == WindowBackend::Wayland ? "Wayland"_str : "X11"_str;
        static auto sandbox = desktop_sandbox();
        auto label = sandbox == DesktopSandbox::Flatpak        ? "Flatpak"_str
                     : sandbox == DesktopSandbox::Snap         ? "Snap"_str
                     : sandbox == DesktopSandbox::NoneDetected ? "No sandbox detected"_str
                                                               : "Unknown sandbox"_str;
        return rstd::format("{}  ·  {}", backend, label);
#else
        return String::make(platform_label(true));
#endif
    }
    void choose(FileChooserMode mode, bool multiple = false) {
        auto &slot = item(Area::Files);
        if (!picker || picker->pending())
            return;
        FileChooserOptions options { .mode = mode,
                                     .title = mode == FileChooserMode::Save        ? "Save as"_Str
                                              : mode == FileChooserMode::Directory ? "Select a folder"_Str
                                                                                   : "Select files"_Str,
                                     .multiple = multiple,
                                     .modal = state::read(modal.value()).unwrap().value() };
        if (mode == FileChooserMode::Save)
            options.current_name = "gallery.txt"_Str;
        if (mode == FileChooserMode::Open) {
            FileChooserFilter all { "All files"_Str }, pdf { "PDF documents"_Str }, media { "Text and images"_Str };
            all.patterns.push({ FileChooserFilterKind::Glob, "*"_Str });
            pdf.patterns.push({ FileChooserFilterKind::MimeType, "application/pdf"_Str });
            media.patterns.push({ FileChooserFilterKind::Glob, "*.txt"_Str });
            media.patterns.push({ FileChooserFilterKind::MimeType, "image/jpeg"_Str });
            options.filters.push(rstd::move(all));
            options.filters.push(rstd::move(pdf));
            options.filters.push(rstd::move(media));
        }
        pending_directory = mode == FileChooserMode::Directory;
        slot.waiting();
        auto accepted = picker->launch(rstd::move(options));
        if (!accepted)
            slot.show(portal_error(accepted.unwrap_err()));
    }
    void chosen(FileChooserResult result) {
        if (!result) {
            item(Area::Files).show(portal_error(result.unwrap_err()));
            return;
        }
        directory = pending_directory;
        selected(*result, Area::Files);
    }
    void selected(const Vec<String> &uris, Area a) {
        if (uris.is_empty()) {
            item(a).show("Nothing selected"_Str);
            return;
        }
        selection.set(uris[usize()].clone()).unwrap();
        auto text = uris.len() == usize(1) ? "1 item"_Str : rstd::format("{} items", uris.len());
        for (usize i; i < uris.len() && i < usize(5); ++i) {
            text.push('\n');
            text.push_str(uris[i].as_str());
        }
        if (uris.len() > usize(5))
            text.push_str("\n…"_str);
        item(a).show(rstd::move(text));
    }
    void open_selected(bool reveal, bool print) {
        auto uri = state::read(selection.value()).unwrap();
        auto path = local_file_path(uri.value().as_str());
        if (!path) {
            item(Area::Open).show("Select or drop a local file first"_Str);
            return;
        }
        auto &slot = item(Area::Open);
        if (print)
            slot.send(desktop.print_file("Vui Gallery"_Str, rstd::move(*path)));
        else if (reveal)
            slot.send(desktop.reveal_item(rstd::move(*path)), "Sent to the desktop"_str);
        else if (directory)
            slot.send(desktop.open_folder(rstd::move(*path)), "Sent to the desktop"_str);
        else
            slot.send(desktop.open_file(rstd::move(*path)), "Sent to the desktop"_str);
    }
    void open_screenshot() {
        auto uri = state::read(screenshot.value()).unwrap();
        auto path = local_file_path(uri.value().as_str());
        if (!path) {
            item(Area::Shot).show(portal_error(path.unwrap_err()));
            return;
        }
        item(Area::Shot).send(desktop.open_file(rstd::move(*path)), "Sent to the desktop"_str);
    }
    void external(bool ask) {
        auto text = url.state().unwrap();
        item(Area::Links).send(desktop.open_uri({ String::make(text.text.text().trim()), ask }), "Sent to the desktop"_str);
    }
    void notify(unsigned mode) {
        auto text = body.state().unwrap();
        DesktopNotification notice { "Vui Gallery"_Str, String::make(text.text.text()) };
#if defined(__linux__)
        if (mode == 1)
            notice.icon_bytes = gallery_icon();
        else
            notice.icon_name = "applications-graphics"_Str;
        if (mode >= 2)
            notice.default_action = 1;
        if (mode == 2)
            notice.buttons.push({ 2, "Acknowledge"_Str });
        if (mode == 3)
            notice.buttons.push({ 3, "Reply"_Str, true });
#else
        (void)mode;
#endif
        service(DesktopService::Notification, runtime.notify(1, rstd::move(notice)));
    }
    auto service_item(DesktopService service) -> Item & {
        if (service == DesktopService::Tray)
            return item(Area::Tray);
        if (service == DesktopService::Shortcut || service == DesktopService::ShortcutConfiguration)
            return item(Area::Shortcut);
        return item(Area::Notice);
    }
    void completed(DesktopService service, const DesktopResult &result);
    void service(DesktopService service, DesktopResult result) {
        if (!result)
            service_item(service).show(portal_error(result.unwrap_err()));
        else if (capabilities.completes_with_event(service))
            service_item(service).show("Waiting for desktop…"_Str, true);
        else
            completed(service, result);
    }
    void watch_appearance();
    void toggle(Area a) {
        auto &slot = item(a);
        if (slot.active) {
            slot.request.close();
            slot.active = false;
            slot.show(a == Area::Drop ? "File drops disabled"_Str : "Removed"_Str);
            return;
        }
        if (a == Area::Drop) {
            auto result = desktop.file_drops([this](Point, const Vec<String> &uris) {
                directory = false;
                selected(uris, Area::Drop);
            });
            if (!result) {
                slot.show(portal_error(result.unwrap_err()));
                return;
            }
            slot.request = rstd::move(*result);
            slot.active = true;
            slot.show("Drop files anywhere in this window"_Str);
            return;
        }
        auto install = [&](DesktopService kind, DesktopOutcome<DesktopLease> lease) {
            if (!lease) {
                slot.show(portal_error(lease.unwrap_err()));
                return;
            }
            slot.request = rstd::move(*lease);
            service(kind, Ok(empty {}));
        };
        if (a == Area::Tray) {
            NativeMenu menu;
            if (capabilities.notifications) {
                menu.items.push({ 1, "Send notification"_Str });
                menu.items.push({});
            }
            menu.items.push({ 2, "Remove tray icon"_Str });
            install(DesktopService::Tray, runtime.tray({ "Vui Gallery"_Str, "applications-graphics"_Str, rstd::move(menu) }));
        } else {
            trigger = "Ctrl + Shift + G"_Str;
            install(DesktopService::Shortcut,
                    runtime.shortcut(2,
                                     { "Activate Vui Gallery"_Str, Key::G, { .shift = true, .control = true } }));
        }
    }
    auto menu(Point point) -> bool;
    void locate() {
        auto meters = distance.state().unwrap(), time = seconds.state().unwrap();
        auto d = rstd::from_str<u32>(meters.text.text()), t = rstd::from_str<u32>(time.text.text());
        if (!d || !t) {
            item(Area::Location).show("Use whole numbers for distance and time"_Str);
            return;
        }
        item(Area::Location).accept(desktop.location({ state::read(precision.value()).unwrap().value(), d->to_primitive(), t->to_primitive() }), [this](LocationSession session) {
            location = Some(rstd::move(session));
            auto &slot = item(Area::Location);
            slot.active = true;
            slot.show("Waiting for a position…"_Str);
            read_location();
        });
    }
    void handle(const DesktopEvent &event);
};
}
