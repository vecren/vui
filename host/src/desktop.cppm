module;
#include <rstd/enum.hpp>
export module vui.host:desktop;
import rstd;
import vui;
using namespace rstd::prelude;

export namespace vui::host {
enum class DesktopColorScheme { NoPreference,
                                Dark,
                                Light };
enum class DesktopPortalError { Unavailable,
                                Unsupported,
                                InvalidArgument,
                                Busy,
                                Cancelled,
                                Failed };
enum class FileChooserMode { Open,
                             Save,
                             Directory };
enum class FileChooserFilterKind { Glob,
                                   MimeType };
struct FileChooserPattern {
    FileChooserFilterKind kind { FileChooserFilterKind::Glob };
    String pattern = String::make();
};
struct FileChooserFilter {
    String label = String::make();
    Vec<FileChooserPattern> patterns;
};
struct FileChooserOptions {
    FileChooserMode mode { FileChooserMode::Open };
    String title = String::make();
    bool multiple {};
    String accept_label = String::make();
    String current_name = String::make();
    // Native filesystem bytes without a trailing NUL.
    Vec<u8> current_folder;
    Vec<FileChooserFilter> filters;
    bool modal { true };
};
struct OpenUriOptions {
    String uri = String::make();
    bool ask {};
};
struct DesktopAppearance {
    DesktopColorScheme color_scheme { DesktopColorScheme::NoPreference };
    Option<u32> accent_rgb;
    Option<bool> high_contrast;
    auto operator==(const DesktopAppearance &) const -> bool = default;
    constexpr operator DesktopColorScheme() const { return color_scheme; }
};
using DesktopAppearanceResult = Result<DesktopAppearance, DesktopPortalError>;
using FileChooserResult = Result<Vec<String>, DesktopPortalError>;
using DesktopResult = Result<empty, DesktopPortalError>;
using OpenUriResult = DesktopResult;
enum class DesktopService { Tray,
                            Shortcut,
                            Notification,
                            NotificationRemoval,
                            ShortcutConfiguration };
struct NativeMenuItem {
    Serial id {};
    String label = String::make();
    bool enabled { true }, checked {};
};
struct NativeMenu {
    Vec<NativeMenuItem> items;
};
struct TrayOptions {
    String title = String::make();
    String icon_name = String::make();
    NativeMenu menu;
};
struct GlobalShortcut {
    String description = String::make();
    Key key { Key::Unknown };
    Modifiers modifiers;
};
#if defined(__linux__) && !defined(__ANDROID__)
struct NotificationButton {
    Serial id {};
    String label = String::make();
    bool reply {};
};
enum class DesktopSandbox { NoneDetected,
                            Flatpak,
                            Snap,
                            Unknown };
auto desktop_sandbox() -> DesktopSandbox;
struct ScreenCastOptions {
    unsigned types { 3 };
    bool multiple {};
};
struct ScreenCastStream {
    Index node {};
    Option<Serial> pipewire_serial;
    Option<Size> size;
    unsigned source_type {};
};
#endif
using DesktopError = DesktopPortalError;
struct DesktopInhibit {
    static constexpr unsigned Logout = 1, SwitchUser = 2, Suspend = 4, Idle = 8;
    static constexpr unsigned All = Logout | SwitchUser | Suspend | Idle;
};
// Support in this backend. The OS may still deny a request or lack a service.
struct DesktopCapabilities {
    bool non_modal_chooser {}, choose_application {}, notification_actions {}, notification_removal {}, shortcut_configuration {};
    bool screenshot {}, interactive_screenshot {}, print_pdf {}, print_pdf_file {}, account {}, camera {}, microphone {}, speakers {}, location {}, screen_cast {}, web_launcher {};
    unsigned inhibit_flags {};
    bool async_tray {}, async_shortcut {}, async_notification {}, async_notification_removal {};
    bool notifications {};

    auto completes_with_event(DesktopService service) const -> bool {
        switch (service) {
        case DesktopService::Tray:
            return async_tray;
        case DesktopService::Shortcut:
            return async_shortcut;
        case DesktopService::Notification:
            return async_notification;
        case DesktopService::NotificationRemoval:
            return async_notification_removal;
        case DesktopService::ShortcutConfiguration:
            return shortcut_configuration;
        }
        return false;
    }
};
enum class DesktopDevice { Microphone,
                           Speakers,
                           Camera };
struct LocationOptions {
    unsigned accuracy { 2 }, distance {}, seconds {};
};
struct LocationFix {
    double latitude {}, longitude {};
    Option<double> accuracy, altitude, speed, heading;
    Option<Serial> timestamp_us;
};
#if defined(__linux__) && !defined(__ANDROID__)
#define VUI_DESKTOP_ACTIONS(...) RSTD_ENUM(DesktopAction, __VA_ARGS__, \
    (InstallLauncher, (String name; Vec<u8> icon; String desktop_file_id; String desktop_entry; String target;)), \
    (UninstallLauncher, (String desktop_file_id;)), (ScreenCast, (ScreenCastOptions options;)))
#define VUI_DESKTOP_UPDATES(...) RSTD_ENUM(DesktopUpdate, __VA_ARGS__, \
    (ScreenCast, (Vec<ScreenCastStream> streams; rstd::sync::Arc<rstd::os::fd::OwnedFd> remote;)))
#else
#define VUI_DESKTOP_ACTIONS(...) RSTD_ENUM(DesktopAction, __VA_ARGS__)
#define VUI_DESKTOP_UPDATES(...) RSTD_ENUM(DesktopUpdate, __VA_ARGS__)
#endif
class DesktopAction {
    VUI_DESKTOP_ACTIONS(
        (Screenshot, (bool interactive;)),
        (Account, (String reason;)),
        (Inhibit, (unsigned flags; String reason;)),
        (Device, (DesktopDevice device;)),
        (Print, (String title; Vec<u8> pdf;)),
        (PrintFile, (String title; rstd::path::PathBuf path;)),
        (Location, (LocationOptions options;)))
};
class DesktopUpdate {
    VUI_DESKTOP_UPDATES(
        (Screenshot, (String uri;)),
        (Account, (String id; String name; String image;)),
        (Inhibited),
        (LocationStarted),
        (Location, (LocationFix fix;)),
        (Finished, (DesktopResult result;)))
};
#undef VUI_DESKTOP_ACTIONS
#undef VUI_DESKTOP_UPDATES
#if defined(__linux__) && !defined(__ANDROID__)
using PortalAction = DesktopAction;
using PortalDevice = DesktopDevice;
using PortalUpdate = DesktopUpdate;
#endif
struct DesktopNotification {
    String title = String::make();
    String body = String::make();
#if defined(__linux__) && !defined(__ANDROID__)
    String icon_name = String::make();
    Vec<u8> icon_bytes;
    Serial default_action {};
    Vec<NotificationButton> buttons;
#endif
};
#if defined(__linux__) && !defined(__ANDROID__)
#define VUI_DESKTOP_EVENTS(...) RSTD_ENUM(DesktopEvent, __VA_ARGS__, \
    (NotificationAction, (Serial id; Serial action; Option<String> reply; String activation_token;)), \
    (ShortcutReleased, (Serial id;)), (ShortcutBinding, (Serial id; String trigger;)))
#else
#define VUI_DESKTOP_EVENTS(...) RSTD_ENUM(DesktopEvent, __VA_ARGS__)
#endif
class DesktopEvent {
    VUI_DESKTOP_EVENTS(
        (Appearance, (DesktopAppearanceResult result;)),
        (Files, (Serial request; FileChooserResult result;)),
        (Uri, (Serial request; OpenUriResult result;)),
        (FileDrop, (Point position; Vec<String> uris;)),
        (TrayAction, (Serial action;)),
        (MenuAction, (Serial request; Serial action;)),
        (Shortcut, (Serial id;)),
        (Update, (Serial request; DesktopUpdate update;)),
        (Service, (DesktopService service; Serial id; DesktopResult result;)))

  public:
    // Zero denotes an event without an outstanding desktop request.
    auto request_id() const -> Serial {
        if (is_Update())
            return as_Update().request;
        if (is_Files())
            return as_Files().request;
        if (is_Uri())
            return as_Uri().request;
        if (is_MenuAction())
            return as_MenuAction().request;
        return 0;
    }
#if defined(__linux__) && !defined(__ANDROID__)
    auto is_Portal() const -> bool { return is_Update(); }
    auto as_Portal() const & -> const auto & { return as_Update(); }
    auto as_Portal() & -> auto & { return as_Update(); }
    static auto Portal(Serial request, DesktopUpdate update) -> DesktopEvent { return Update(request, rstd::move(update)); }
#endif
};
#undef VUI_DESKTOP_EVENTS
} // namespace vui::host

namespace vui::host::detail {
enum class DesktopPathAction { File,
                               Folder,
                               Reveal };

auto contains_nul(slice<u8> bytes) -> bool {
    for (auto byte : bytes)
        if (byte == u8())
            return true;
    return false;
}

auto desktop_pdf_header(slice<u8> bytes) -> bool {
    using namespace rstd::literals;
    const auto signature = "%PDF-"_bytes;
    if (bytes.len() < usize(8))
        return false;
    for (usize i; i < signature.len(); ++i)
        if (bytes[i] != signature[i])
            return false;
    return true;
}

#if (defined(__linux__) && !defined(__ANDROID__)) || defined(__APPLE__)
auto open_pdf_file(ref<rstd::path::Path> path) -> Result<rstd::fs::File, DesktopError> {
    auto file = rstd::fs::OpenOptions::make().read(true).nonblock(true).open(path);
    if (!file)
        return Err(DesktopError::Failed);
    auto info = file->metadata();
    if (!info)
        return Err(DesktopError::Failed);
    if (!info->is_file() || info->len() < u64(8))
        return Err(DesktopError::InvalidArgument);
    // The printer receives the same descriptor with its cursor still at zero.
    array<u8, 8> header {};
    if (!file->read_exact_at(header.as_mut_slice(), u64(0)))
        return Err(DesktopError::Failed);
    if (!desktop_pdf_header(header.as_slice()))
        return Err(DesktopError::InvalidArgument);
    return Ok(rstd::move(*file));
}
#endif

auto valid_label(const String &text) -> bool {
    return !text.is_empty() && !contains_nul(text.as_str().as_bytes());
}
auto valid_items(const NativeMenu &menu) -> bool {
    const auto &items = menu.items;
    if (items.len() > usize(256))
        return false;
    for (usize i; i < items.len(); ++i) {
        const auto &item = items[i];
        if (!item.id) {
            if (!i.to_primitive() || i + usize(1) == items.len() || !items[i - usize(1)].id ||
                !item.label.is_empty() || item.checked)
                return false;
            continue;
        }
        if (!valid_label(item.label))
            return false;
        for (usize j; j < i; ++j)
            if (items[j].id == item.id)
                return false;
    }
    return true;
}
auto validate_menu(Serial request, Point position, const NativeMenu &menu) -> Result<empty, DesktopPortalError> {
    if (!request || !__builtin_isfinite(position.x) || !__builtin_isfinite(position.y) ||
        menu.items.is_empty() || !valid_items(menu))
        return Err(DesktopPortalError::InvalidArgument);
    return Ok(empty {});
}
auto validate_tray(const TrayOptions &tray) -> Result<empty, DesktopPortalError> {
    if (!valid_label(tray.title) || contains_nul(tray.icon_name.as_str().as_bytes()) || !valid_items(tray.menu))
        return Err(DesktopPortalError::InvalidArgument);
    return Ok(empty {});
}
auto validate_shortcut(Serial id, const GlobalShortcut &shortcut) -> Result<empty, DesktopPortalError> {
    const auto &m = shortcut.modifiers;
    if (!id || !valid_label(shortcut.description) || !(m.control || m.alt || m.meta) ||
        (shortcut.key != Key::Space && (shortcut.key < Key::A || shortcut.key > Key::Z)))
        return Err(DesktopPortalError::InvalidArgument);
    return Ok(empty {});
}
auto validate_notification(Serial id, const DesktopNotification &notification) -> Result<empty, DesktopPortalError> {
    if (!id || !valid_label(notification.title) || contains_nul(notification.body.as_str().as_bytes()))
        return Err(DesktopPortalError::InvalidArgument);
    return Ok(empty {});
}

auto uri_has_scheme(ref<str> text) -> bool {
    const auto bytes = text.as_bytes();
    bool colon {};
    for (usize i; i < bytes.len(); ++i) {
        const auto byte = bytes[i].to_primitive();
        if (byte <= ' ' || byte == 127)
            return false;
        if (colon)
            continue;
        const bool letter = (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z');
        if (letter)
            continue;
        if (i == usize())
            return false;
        if (byte == ':')
            colon = true;
        else if ((byte < '0' || byte > '9') && byte != '+' && byte != '-' && byte != '.')
            return false;
    }
    return colon;
}

auto local_uri(ref<str> text) -> bool {
    const auto bytes = text.as_bytes();
    return bytes.len() >= usize(5) &&
           (bytes[usize(0)] == u8('f') || bytes[usize(0)] == u8('F')) &&
           (bytes[usize(1)] == u8('i') || bytes[usize(1)] == u8('I')) &&
           (bytes[usize(2)] == u8('l') || bytes[usize(2)] == u8('L')) &&
           (bytes[usize(3)] == u8('e') || bytes[usize(3)] == u8('E')) && bytes[usize(4)] == u8(':');
}

auto local_uri_bytes(ref<str> uri, Vec<u8> *decoded) -> bool {
    using namespace rstd::literals;
    if (!local_uri(uri) || !uri_has_scheme(uri))
        return false;
    auto line = uri.as_bytes();
    auto path = rstd::str_::from_utf8(line.subslice(usize(5), line.len() - usize(5))).unwrap();
    usize offset(5);
    if (path.starts_with("//localhost/"_str))
        offset += usize(11);
    else if (path.starts_with("///"_str))
        offset += usize(2);
    else if (!path.starts_with("/"_str) || path.starts_with("//"_str))
        return false;
#if defined(_WIN32)
    // file:///C:/... has one URI root separator before the drive.
    ++offset;
#endif
    auto hex = [](unsigned c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    };
    for (usize i = offset; i < line.len(); ++i) {
        auto byte = line[i];
        if (byte == u8('?') || byte == u8('#') || byte == u8('\\'))
            return false;
        if (byte == u8('%')) {
            if (i + usize(2) >= line.len())
                return false;
            const int high = hex(line[i + usize(1)].to_primitive()), low = hex(line[i + usize(2)].to_primitive());
            if (high < 0 || low < 0 || !(high || low))
                return false;
            byte = u8(high * 16 + low);
#if defined(_WIN32)
            if (byte == u8('/') || byte == u8('\\'))
                return false;
#endif
            i += usize(2);
        }
#if defined(_WIN32)
        if (byte == u8('/'))
            byte = u8('\\');
#endif
        if (decoded)
            decoded->push(u8(byte));
    }
    return true;
}
auto parse_file_drop(slice<u8> bytes) -> Vec<String> {
    using namespace rstd::literals;
    Vec<String> files;
    if (bytes.len() > usize(1024 * 1024))
        return {};
    for (usize start; start < bytes.len();) {
        auto end = start;
        while (end < bytes.len() && bytes[end] != u8('\n'))
            ++end;
        auto count = end - start;
        if (count != usize() && bytes[end - usize(1)] == u8('\r'))
            --count;
        auto line = bytes.subslice(start, count);
        start = end + usize(1);
        if (line.is_empty() || line[usize()] == u8('#'))
            continue;
        auto text = rstd::str_::from_utf8(line);
        if (!text || files.len() >= usize(4096) || !local_uri_bytes(*text, nullptr))
            return {};
        files.push(String::make(*text));
    }
    return files;
}

auto validate_open_uri(const OpenUriOptions &options) -> Result<empty, DesktopPortalError> {
    if (!uri_has_scheme(options.uri.as_str()))
        return Err(DesktopPortalError::InvalidArgument);
    if (local_uri(options.uri.as_str()))
        return Err(DesktopPortalError::Unsupported);
    return Ok(empty {});
}

auto validate_local_path(ref<rstd::path::Path> path) -> Result<empty, DesktopPortalError> {
    if (!path.is_absolute() || contains_nul(path.as_os_str().as_encoded_bytes()))
        return Err(DesktopPortalError::InvalidArgument);
    return Ok(empty {});
}

auto validate_file_chooser(const FileChooserOptions &options) -> Result<empty, DesktopPortalError> {
#if !defined(__linux__) || defined(__ANDROID__)
    if (!options.modal)
        return Err(DesktopError::Unsupported);
#endif
    const auto mode = options.mode;
    if ((mode != FileChooserMode::Open && mode != FileChooserMode::Save && mode != FileChooserMode::Directory) ||
        (mode == FileChooserMode::Save && options.multiple) ||
        (mode != FileChooserMode::Save && !options.current_name.is_empty()) ||
        contains_nul(options.title.as_str().as_bytes()) || contains_nul(options.accept_label.as_str().as_bytes()) ||
        contains_nul(options.current_name.as_str().as_bytes()) || contains_nul(options.current_folder.as_slice()))
        return Err(DesktopPortalError::InvalidArgument);

    for (const auto &filter : options.filters) {
        if (contains_nul(filter.label.as_str().as_bytes()))
            return Err(DesktopPortalError::InvalidArgument);
        for (const auto &pattern : filter.patterns)
            if (contains_nul(pattern.pattern.as_str().as_bytes()) ||
                (pattern.kind != FileChooserFilterKind::Glob && pattern.kind != FileChooserFilterKind::MimeType))
                return Err(DesktopPortalError::InvalidArgument);
    }
    return Ok(empty {});
}
} // namespace vui::host::detail

#if (defined(__linux__) && !defined(__ANDROID__)) || defined(__APPLE__) || defined(_WIN32)
export namespace vui::host {
auto local_file_path(ref<str> uri) -> Result<rstd::path::PathBuf, DesktopPortalError> {
    Vec<u8> bytes;
    if (!detail::local_uri_bytes(uri, &bytes))
        return Err(DesktopPortalError::InvalidArgument);
#if defined(_WIN32)
    // Only drive-rooted paths are local. Reject UNC and device namespaces.
    if (bytes.len() < usize(3) || bytes[usize(1)] != u8(':') || bytes[usize(2)] != u8('\\'))
        return Err(DesktopPortalError::InvalidArgument);
    const auto drive = bytes.as_slice()[usize()].to_primitive();
    if (!(drive >= 'A' && drive <= 'Z') && !(drive >= 'a' && drive <= 'z'))
        return Err(DesktopPortalError::InvalidArgument);
    auto name = String::from_utf8(rstd::move(bytes));
    if (!name)
        return Err(DesktopPortalError::InvalidArgument);
    return Ok(rstd::path::PathBuf::from(rstd::move(name).unwrap()));
#else
    return Ok(rstd::path::PathBuf::from(rstd::os::unix::ffi::OsStringExt::from_vec(rstd::move(bytes))));
#endif
}
}
#endif
