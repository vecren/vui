module vui.host;
import :desktop;
import :platform.win32.desktop;
import :platform.win32.desktop_ffi;
import :platform.win32.location_ffi;
import :platform.win32.ffi;
import :platform.win32.signal;
import rstd;
import vui;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::host::detail {
namespace {
auto wide(ref<rstd::ffi::OsStr> text) -> Vec<wchar_t> {
    Vec<wchar_t> result;
    auto units = rstd::os::windows::ffi::OsStrExt::encode_wide(text);
    while (auto unit = units.next())
        result.push(static_cast<wchar_t>(unit->to_primitive()));
    result.push(L'\0');
    return result;
}

auto optional_text(const Vec<wchar_t> &text) -> const wchar_t * {
    return text.len() > usize(1) ? text.as_slice().as_raw_ptr() : nullptr;
}

auto utf8(const wchar_t *path) -> Option<String> {
    Vec<u16> units;
    for (; *path; ++path)
        units.push(u16(*path));
    auto storage = rstd::os::windows::ffi::OsStringExt::from_wide(units.as_slice());
    auto text = storage.as_os_str().to_str();
    if (!text)
        return None();
    return Some(String::make(*text));
}

auto file_uri(const wchar_t *path) -> Option<String> {
    auto text = utf8(path);
    if (!text)
        return None();
    auto name = text->as_str();
    bool unc {};
    if (auto remote = name.strip_prefix("\\\\?\\UNC\\"_str)) {
        name = *remote;
        unc = true;
    } else if (auto local = name.strip_prefix("\\\\?\\"_str)) {
        name = *local;
    } else if (auto remote = name.strip_prefix("\\\\"_str)) {
        name = *remote;
        unc = true;
    }
    auto uri = unc ? "file://"_Str : "file:///"_Str;
    constexpr char hex[] = "0123456789ABCDEF";
    for (const auto byte : name.as_bytes()) {
        const auto c = byte.to_primitive();
        if (c == '\\')
            uri.push('/');
        else if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 c == '-' || c == '.' || c == '_' || c == '~' || c == '/' || c == ':')
            uri.push_ascii(byte);
        else {
            uri.push('%');
            uri.push(hex[c >> 4]);
            uri.push(hex[c & 15]);
        }
    }
    return Some(rstd::move(uri));
}

auto shell_error(ffi::ShellResult result) -> DesktopPortalError {
    switch (result) {
    case ffi::ShellResult::Cancelled:
        return DesktopPortalError::Cancelled;
    case ffi::ShellResult::Unavailable:
        return DesktopPortalError::Unavailable;
    case ffi::ShellResult::Invalid:
        return DesktopPortalError::InvalidArgument;
    default:
        return DesktopPortalError::Failed;
    }
}

auto filter_spec(const FileChooserFilter &filter) -> Option<Vec<wchar_t>> {
    Vec<wchar_t> spec;
    for (const auto &entry : filter.patterns) {
        if (!spec.is_empty())
            spec.push(L';');
        auto pattern = entry.pattern.as_str();
        if (entry.kind == FileChooserFilterKind::MimeType) {
            if (pattern == "image/png"_str)
                pattern = "*.png"_str;
            else if (pattern == "image/jpeg"_str)
                pattern = "*.jpg;*.jpeg;*.jpe"_str;
            else if (pattern == "image/gif"_str)
                pattern = "*.gif"_str;
            else if (pattern == "image/bmp"_str)
                pattern = "*.bmp"_str;
            else if (pattern == "application/pdf"_str)
                pattern = "*.pdf"_str;
            else if (pattern == "application/zip"_str)
                pattern = "*.zip"_str;
            else
                return None();
        } else if (pattern.is_empty() || pattern.contains(";"_str)) {
            return None();
        }
        const auto units = wide(pattern);
        for (usize i {}; i + usize(1) < units.len(); ++i) {
            auto c = units[i];
            // Windows filters are case insensitive and have no glob character classes.
            if (c == L'[') {
                if (i + usize(4) >= units.len() || units[i + usize(3)] != L']')
                    return None();
                c = units[i + usize(1)] | 32;
                if (c < L'a' || c > L'z' || (units[i + usize(1)] ^ units[i + usize(2)]) != 32)
                    return None();
                i += usize(3);
            }
            spec.push(wchar_t(c));
        }
    }
    if (spec.is_empty())
        return None();
    spec.push(L'\0');
    return Some(rstd::move(spec));
}
} // namespace

auto Win32Desktop::choose(const FileChooserOptions &options) -> FileChooserResult {
    const auto title = wide(options.title.as_str());
    const auto label = wide(options.accept_label.as_str());
    const auto name = wide(options.current_name.as_str());
    Vec<wchar_t> folder;
    if (!options.current_folder.is_empty()) {
        const auto path = rstd::str_::from_utf8(options.current_folder.as_slice());
        if (!path)
            return Err(DesktopPortalError::InvalidArgument);
        folder = wide(*path);
    }
    Vec<Vec<wchar_t>> strings;
    Vec<ffi::ShellFilter> filters;
    for (const auto &filter : options.filters) {
        auto spec = filter_spec(filter);
        if (!spec)
            return Err(DesktopPortalError::Unsupported);
        strings.push(wide(filter.label.as_str()));
        strings.push(rstd::move(spec).unwrap());
        const auto end = strings.len();
        filters.push({ strings[end - usize(2)].as_slice().as_raw_ptr(), strings[end - usize(1)].as_slice().as_raw_ptr() });
    }
    ffi::ShellChooser args {
        options.mode == FileChooserMode::Save,
        options.mode == FileChooserMode::Directory,
        options.multiple,
        optional_text(title),
        optional_text(label),
        optional_text(name),
        optional_text(folder),
        static_cast<unsigned>(filters.len().to_primitive()),
        filters.as_slice().as_raw_ptr()
    };
    Vec<String> uris;
    auto ready = [&] {
        auto queue = queue_.lock().unwrap();
        return !queue->closed && !queue->cancelled;
    };
    const auto result = dialog_.show(window_, args, ready, [&](const wchar_t *path) {
        auto uri = file_uri(path);
        if (!uri)
            return false;
        uris.push(rstd::move(uri).unwrap());
        return true;
    });
    if (result != ffi::ShellResult::Success)
        return Err(shell_error(result));
    return Ok(rstd::move(uris));
}

void Win32Desktop::emit(DesktopEvent event) {
    auto queue = queue_.lock().unwrap();
    if (queue->closed || queue->slots() >= usize(64))
        return;
    queue->events.push(rstd::move(event));
    changed_->notify();
}

auto Win32Desktop::set_file_drop(bool enabled) -> Result<empty, DesktopPortalError> {
    dropping_ = enabled;
    ffi::accept_files(window_, enabled);
    return Ok(empty {});
}

void Win32Desktop::drop(ffi::WPARAM handle) {
    ffi::FileDrop files(handle);
    ffi::POINT position {};
    if (!dropping_ || !files.position(position))
        return;
    Vec<String> uris;
    Vec<wchar_t> path;
    const auto count = files.count();
    if (count > 4096)
        return;
    usize bytes;
    for (ffi::UINT i = 0; i < count; ++i) {
        const auto length = files.file(i);
        if (!length || length > 32767)
            continue;
        path.resize(usize(length + 1), wchar_t {});
        if (files.file(i, path.as_mut_slice().as_raw_ptr(), length + 1) != length)
            continue;
        if (auto uri = file_uri(path.as_slice().as_raw_ptr())) {
            bytes += uri->len();
            if (bytes > usize(1024 * 1024))
                return;
            uris.push(rstd::move(uri).unwrap());
        }
    }
    if (!uris.is_empty())
        emit(DesktopEvent::FileDrop(logical_point(position, ffi::GetDpiForWindow(window_)), rstd::move(uris)));
}

auto Win32Desktop::apply_tray(const TrayOptions &options) -> Result<empty, DesktopPortalError> {
    const auto title = wide(options.title.as_str());
    if (title.len() > usize(128))
        return Err(DesktopPortalError::InvalidArgument);
    const auto icon = wide(options.icon_name.as_str());
    if (!tray_icon_.tray(window_, optional_text(title), optional_text(icon)))
        return Err(DesktopPortalError::Unavailable);
    return Ok(empty {});
}

auto Win32Desktop::set_tray(TrayOptions options) -> Result<empty, DesktopPortalError> {
    if (auto valid = validate_tray(options); !valid)
        return valid;
    if (auto applied = apply_tray(options); !applied)
        return applied;
    if (tray_open_)
        ffi::PopupMenu::cancel();
    tray_ = Some(rstd::move(options));
    return Ok(empty {});
}

auto Win32Desktop::remove_tray() -> Result<empty, DesktopPortalError> {
    if (!tray_icon_.remove())
        return Err(DesktopPortalError::Failed);
    if (tray_open_)
        ffi::PopupMenu::cancel();
    tray_ = None();
    return Ok(empty {});
}

auto Win32Desktop::notify(Serial id, const DesktopNotification &notification) -> Result<empty, DesktopPortalError> {
    if (auto valid = validate_notification(id, notification); !valid)
        return valid;
    const auto title = wide(notification.title.as_str());
    const auto body = wide(notification.body.as_str());
    if (title.len() > usize(64) || body.len() > usize(256))
        return Err(DesktopPortalError::InvalidArgument);
    if (notification_id_ && notification_id_ != id) {
        if (auto removed = remove_notification(notification_id_); !removed)
            return removed;
    }
    if (!notification_icon_.notify(window_, title.as_slice().as_raw_ptr(), body.as_slice().as_raw_ptr()))
        return Err(DesktopPortalError::Unavailable);
    notification_id_ = id;
    return Ok(empty {});
}

auto Win32Desktop::remove_notification(Serial id) -> DesktopResult {
    if (!id || id != notification_id_)
        return Err(DesktopPortalError::InvalidArgument);
    if (!notification_icon_.remove())
        return Err(DesktopPortalError::Unavailable);
    notification_id_ = 0;
    return Ok(empty {});
}

auto Win32Desktop::register_shortcut(Serial id, const GlobalShortcut &shortcut) -> Result<empty, DesktopPortalError> {
    if (auto valid = validate_shortcut(id, shortcut); !valid)
        return valid;
    for (const auto &item : shortcuts_)
        if (item.id == id)
            return Err(DesktopPortalError::Busy);
    if (shortcuts_.len() >= usize(0xbfff))
        return Err(DesktopPortalError::Busy);
    // A queued WM_HOTKEY can outlive its registration. Keep the native token independent of the public id.
    int token;
    for (;;) {
        token = next_token_;
        next_token_ = next_token_ == 0xbfff ? 1 : next_token_ + 1;
        bool taken = false;
        for (const auto &item : shortcuts_)
            taken |= item.token == token;
        if (!taken)
            break;
    }
    const auto &m = shortcut.modifiers;
    const auto key = shortcut.key == Key::Space ? ' ' : 'A' + unsigned(shortcut.key) - unsigned(Key::A);
    const auto status = ffi::register_shortcut(window_, token, key, m.shift, m.control, m.alt, m.meta);
    if (status != ffi::ShortcutStatus::Ok)
        return Err(status == ffi::ShortcutStatus::Busy ? DesktopPortalError::Busy : DesktopPortalError::Failed);
    shortcuts_.push({ id, token });
    return Ok(empty {});
}

auto Win32Desktop::unregister_shortcut(Serial id) -> Result<empty, DesktopPortalError> {
    for (usize i {}; i < shortcuts_.len(); ++i) {
        if (shortcuts_[i].id != id)
            continue;
        if (!ffi::unregister_shortcut(window_, shortcuts_[i].token))
            return Err(DesktopPortalError::Failed);
        shortcuts_.remove(i);
        return Ok(empty {});
    }
    return Err(DesktopPortalError::InvalidArgument);
}

auto Win32Desktop::show_menu(Serial id, Point position, const NativeMenu &menu) const -> Result<empty, DesktopPortalError> {
    if (auto valid = validate_menu(id, position, menu); !valid)
        return valid;
    NativeMenu owned;
    for (const auto &item : menu.items)
        owned.items.push({ item.id, item.label.clone(), item.enabled, item.checked });
    Request request { id };
    request.menu = Some(rstd::move(owned));
    request.position = position;
    return enqueue(rstd::move(request));
}

auto Win32Desktop::popup(const NativeMenu &menu, ffi::POINT position, bool tray) -> Serial {
    ffi::PopupMenu popup;
    Vec<Serial> actions;
    for (const auto &item : menu.items) {
        if (!item.id) {
            if (!popup.append(0, nullptr, false, false))
                return 0;
            continue;
        }
        auto label = wide(item.label.as_str());
        Vec<wchar_t> escaped;
        for (auto c : label) {
            if (c == L'&')
                escaped.push(wchar_t(c));
            escaped.push(wchar_t(c));
        }
        actions.push(Serial(item.id));
        if (!popup.append(unsigned(actions.len().to_primitive()), optional_text(escaped), item.enabled, item.checked))
            return 0;
    }
    // TrackPopupMenuEx pumps messages. The application can replace or remove the tray before it returns.
    tracking_ = true;
    tray_open_ = tray;
    const auto index = usize(popup.show(window_, position, tray));
    tracking_ = tray_open_ = false;
    return index > usize() && index <= actions.len() ? actions[index - usize(1)] : 0;
}

auto Win32Desktop::run(const Request &request) -> DesktopEvent {
    if (request.menu) {
        const auto dpi = ffi::GetDpiForWindow(window_);
        const auto scale = double(dpi ? dpi : 96) / 96;
        const auto x = __builtin_round(request.position.x * scale);
        const auto y = __builtin_round(request.position.y * scale);
        constexpr auto low = i32::MIN.to_primitive();
        constexpr auto high = i32::MAX.to_primitive();
        if (x < low || x > high || y < low || y > high)
            return DesktopEvent::MenuAction(request.id, 0);
        return DesktopEvent::MenuAction(request.id, popup(*request.menu, { long(x), long(y) }, false));
    }
    if (request.chooser)
        return DesktopEvent::Files(request.id, choose(*request.chooser));
    const auto result = ffi::open_shell_target(window_, request.target, request.name.as_slice().as_raw_ptr());
    if (result != ffi::ShellResult::Success)
        return DesktopEvent::Uri(request.id, Err(shell_error(result)));
    return DesktopEvent::Uri(request.id, Ok(empty {}));
}

auto Win32Desktop::run_action(const DesktopAction &action, Option<DesktopUpdate> &update, ffi::PowerHold &power,
                              ffi::DesktopPng &png) -> DesktopResult {
    if (action.is_Account()) {
        ffi::ShellAccount account;
        if (!account.current())
            return Err(DesktopPortalError::Unavailable);
        auto id = utf8(account.sid);
        auto name = utf8(account.name);
        if (!id || !name)
            return Err(DesktopPortalError::Failed);
        update = Some(DesktopUpdate::Account(rstd::move(*id), rstd::move(*name), String::make()));
    } else if (action.is_Inhibit()) {
        const auto &inhibit = action.as_Inhibit();
        const auto reason = wide(inhibit.reason.as_str());
        if (!power.acquire(inhibit.flags & DesktopInhibit::Idle, optional_text(reason)))
            return Err(DesktopPortalError::Unavailable);
        update = Some(DesktopUpdate::Inhibited());
    } else if (action.is_Screenshot()) {
        if (!png.capture())
            return Err(DesktopPortalError::Failed);
        auto uri = file_uri(png.path());
        if (!uri)
            return Err(DesktopPortalError::Failed);
        update = Some(DesktopUpdate::Screenshot(rstd::move(*uri)));
    } else if (action.is_PrintFile()) {
        const auto &print = action.as_PrintFile();
        const auto path = wide(print.path.as_path().as_os_str());
        const auto title = wide(print.title.as_str());
        ffi::PdfPrint job;
        array<u8, 8> header {};
        const auto opened = job.open(path.as_slice().as_raw_ptr(), header.as_mut_slice().as_raw_ptr(), header.len().to_primitive());
        if (opened != ffi::ShellResult::Success)
            return Err(shell_error(opened));
        if (!desktop_pdf_header(header.as_slice()))
            return Err(DesktopPortalError::InvalidArgument);
        {
            auto queue = queue_.lock().unwrap();
            if (queue->closed || queue->cancelled)
                return Err(DesktopPortalError::Cancelled);
            confirming_ = true;
        }
        const auto confirmed = job.confirm(window_, optional_text(title));
        confirming_ = false;
        if (confirmed != ffi::ShellResult::Success)
            return Err(shell_error(confirmed));
        {
            auto queue = queue_.lock().unwrap();
            if (queue->closed || queue->cancelled)
                return Err(DesktopPortalError::Cancelled);
            queue->cancellable = false;
        }
        if (const auto status = job.submit(window_); status != ffi::ShellResult::Success)
            return Err(shell_error(status));
    } else {
        return Err(DesktopPortalError::Unsupported);
    }
    return Ok(empty {});
}

auto Win32Desktop::submit(Serial id, DesktopAction action) const -> DesktopResult {
    if (action.is_Location() && action.as_Location().options.seconds > ~0u / 1000u)
        return Err(DesktopPortalError::InvalidArgument);
    return enqueue({ .id = id, .action = Some(rstd::move(action)) });
}

auto Win32Desktop::post() const -> bool {
    return ffi::PostMessageW(window_, ffi::msg_desktop, 0, 0) != 0;
}

auto Win32Desktop::enqueue(Request request) const -> Result<empty, DesktopPortalError> {
    if (!request.id)
        return Err(DesktopPortalError::InvalidArgument);
    auto queue = queue_.lock().unwrap();
    if (queue->closed || (!shell_ready_ && !request.menu &&
                          !(request.action && (request.action->is_Account() || request.action->is_Inhibit()))))
        return Err(DesktopPortalError::Unavailable);
    const bool location = request.action && request.action->is_Location();
    if (queue->running == request.id || queue->location.id == request.id || (location && queue->location.id) ||
        queue->slots() + request.slots() > usize(64))
        return Err(DesktopPortalError::Busy);
    for (const auto &hold : queue->holds)
        if (hold.id == request.id)
            return Err(DesktopPortalError::Busy);
    for (const auto &pending : queue->pending)
        if (pending.id == request.id)
            return Err(DesktopPortalError::Busy);
    for (const auto &event : queue->events)
        if (event.request_id() == request.id)
            return Err(DesktopPortalError::Busy);
    if (location) {
        if (!ffi::PostMessageW(window_, ffi::msg_location, 0, 0))
            return Err(DesktopPortalError::Failed);
        queue->location = { request.id, request.action->as_Location().options };
        return Ok(empty {});
    }
    if (!post())
        return Err(DesktopPortalError::Failed);
    queue->pending.push(rstd::move(request));
    return Ok(empty {});
}

auto Win32Desktop::choose_files(Serial id, FileChooserOptions options) const -> Result<empty, DesktopPortalError> {
    if (auto valid = validate_file_chooser(options); !valid)
        return valid;
    if (options.mode == FileChooserMode::Directory && !options.filters.is_empty())
        return Err(DesktopPortalError::Unsupported);
    return enqueue({ id, Some(rstd::move(options)) });
}

auto Win32Desktop::open_uri(Serial id, OpenUriOptions options) const -> Result<empty, DesktopPortalError> {
    if (auto valid = validate_open_uri(options); !valid)
        return valid;
    // ShellExecute treats a single-letter scheme as a drive designator.
    if (options.ask || options.uri.as_str().as_bytes()[usize(1)] == u8(':'))
        return Err(DesktopPortalError::Unsupported);
    return enqueue({ id, {}, ffi::ShellTarget::Uri, wide(options.uri.as_str()) });
}

auto Win32Desktop::open_path(Serial id, DesktopPathAction action, rstd::path::PathBuf path) const
    -> Result<empty, DesktopPortalError> {
    if (auto valid = validate_local_path(path.as_path()); !valid)
        return valid;
    const auto kind = action == DesktopPathAction::File     ? ffi::ShellTarget::File
                      : action == DesktopPathAction::Folder ? ffi::ShellTarget::Folder
                                                            : ffi::ShellTarget::Reveal;
    return enqueue({ id, {}, kind, wide(path.as_path().as_os_str()) });
}

auto Win32Desktop::cancel(Serial id) const -> bool {
    auto queue = queue_.lock().unwrap();
    if (!id || queue->closed)
        return false;
    if (queue->location.id == id) {
        if (queue->location.cancelled || !ffi::PostMessageW(window_, ffi::msg_location, 0, 0))
            return false;
        queue->location.cancelled = true;
        return true;
    }
    if (queue->running == id) {
        if (!queue->cancellable || queue->cancelled || !post())
            return false;
        queue->cancelled = true;
        return true;
    }
    for (usize i {}; i < queue->holds.len(); ++i) {
        if (queue->holds[i].id != id)
            continue;
        queue->holds.remove(i);
        queue->events.push(DesktopEvent::Update(id, DesktopUpdate::Finished(Err(DesktopPortalError::Cancelled))));
        changed_->notify();
        return true;
    }
    for (usize i {}; i < queue->pending.len(); ++i) {
        if (queue->pending[i].id != id)
            continue;
        auto request = queue->pending.remove(i);
        queue->events.push(request.cancelled_event());
        changed_->notify();
        return true;
    }
    return false;
}

auto Win32Desktop::watch_appearance() const -> Result<empty, DesktopPortalError> {
    auto queue = queue_.lock().unwrap();
    if (queue->closed)
        return Err(DesktopPortalError::Unavailable);
    if (!queue->watching && !post())
        return Err(DesktopPortalError::Failed);
    queue->watching = true;
    return Ok(empty {});
}

void Win32Desktop::refresh_appearance(bool changed) {
    {
        auto queue = queue_.lock().unwrap();
        if (queue->closed || !queue->watching || (!changed && queue->appearance))
            return;
    }
    const auto settings = ffi::desktop_settings();
    DesktopAppearance value;
    if (settings.light >= 0)
        value.color_scheme = settings.light ? DesktopColorScheme::Light : DesktopColorScheme::Dark;
    if (settings.contrast >= 0)
        value.high_contrast = Some(settings.contrast != 0);
    if (settings.accent >= 0)
        value.accent_rgb = Some(u32(settings.accent));
    auto queue = queue_.lock().unwrap();
    if (queue->closed || (queue->appearance && *queue->appearance == value))
        return;
    queue->appearance = Some(value);
    for (auto &event : queue->events)
        if (event.is_Appearance()) {
            event = DesktopEvent::Appearance(Ok(value));
            return;
        }
    queue->events.push(DesktopEvent::Appearance(Ok(value)));
    changed_->notify();
}

void Win32Desktop::dispatch() {
    for (;;) {
        Option<Request> next;
        bool cancel {};
        {
            auto queue = queue_.lock().unwrap();
            if (queue->closed)
                return;
            // IFileDialog::Show pumps window messages, including cancellation.
            if (queue->running) {
                cancel = queue->cancelled;
            } else if (!tracking_ && !queue->pending.is_empty()) {
                next = Some(queue->pending.remove(usize()));
                queue->running = next->id;
                queue->running_slots = next->slots();
                queue->cancellable = next->chooser.is_some() || next->menu.is_some() || next->action.is_some();
            }
        }
        if (cancel) {
            if (confirming_)
                ffi::PdfPrint::cancel(window_);
            else if (tracking_)
                ffi::PopupMenu::cancel();
            else
                dialog_.cancel();
        }
        if (!next)
            return;
        Option<DesktopUpdate> update;
        ffi::PowerHold power;
        ffi::DesktopPng png;
        auto event = next->action
                         ? DesktopEvent::Update(next->id, DesktopUpdate::Finished(run_action(*next->action, update, power, png)))
                         : run(*next);
        auto queue = queue_.lock().unwrap();
        if (queue->closed)
            return;
        bool held {};
        if (queue->cancelled) {
            event = next->cancelled_event();
        } else if (update) {
            if (update->is_Inhibited()) {
                queue->holds.push({ next->id, rstd::move(power) });
                held = true;
            } else if (update->is_Screenshot()) {
                queue->screenshots.push(rstd::move(png));
            }
            queue->events.push(DesktopEvent::Update(next->id, rstd::move(*update)));
        }
        queue->running = 0;
        queue->running_slots = usize();
        queue->cancellable = queue->cancelled = false;
        if (!held)
            queue->events.push(rstd::move(event));
        changed_->notify();
    }
}

void Win32Desktop::poll_location() {
    // Activation and event revocation can dispatch nested window messages.
    if (polling_location_) {
        location_pending_ = true;
        return;
    }
    polling_location_ = true;
    do {
        location_pending_ = false;
        advance_location();
    } while (location_pending_);
    polling_location_ = false;
}

void Win32Desktop::advance_location() {
    using State = ffi::location::State;
    Location request;
    {
        auto queue = queue_.lock().unwrap();
        if (queue->closed || !queue->location.id)
            return;
        request = queue->location;
    }
    auto update = request.cancelled ? ffi::location::Update { State::Cancelled } : location_.poll(window_, request.options);
    {
        auto queue = queue_.lock().unwrap();
        auto &current = queue->location;
        if (queue->closed || current.cancelled)
            update.state = State::Cancelled;
        if (update.state == State::Waiting)
            return;
        if (update.state == State::Started) {
            current.started = true;
            queue->events.push(DesktopEvent::Update(request.id, DesktopUpdate::LocationStarted()));
            changed_->notify();
            return;
        }
        if (update.state == State::Position) {
            auto value = DesktopUpdate::Location(rstd::move(update.fix));
            if (current.unread) {
                for (auto &event : queue->events) {
                    if (event.request_id() == request.id && event.is_Update() && event.as_Update().update.is_Location()) {
                        event = DesktopEvent::Update(request.id, rstd::move(value));
                        return;
                    }
                }
            }
            current.unread = true;
            queue->events.push(DesktopEvent::Update(request.id, rstd::move(value)));
            changed_->notify();
            return;
        }
    }
    location_.stop();
    auto queue = queue_.lock().unwrap();
    if (queue->closed)
        return;
    const auto error = queue->location.cancelled || update.state == State::Cancelled ? DesktopPortalError::Cancelled
                       : update.state == State::Unavailable                          ? DesktopPortalError::Unavailable
                                                                                     : DesktopPortalError::Failed;
    queue->location = {};
    queue->events.push(DesktopEvent::Update(request.id, DesktopUpdate::Finished(Err(error))));
    changed_->notify();
}

auto Win32Desktop::message(ffi::UINT value, ffi::WPARAM wparam, ffi::LPARAM lparam) -> bool {
    if (value == ffi::msg_location) {
        poll_location();
        return true;
    }
    if (value == ffi::msg_files) {
        drop(wparam);
        return true;
    }
    if (value == ffi::msg_shortcut) {
        for (const auto &item : shortcuts_)
            if (ffi::WPARAM(item.token) == wparam) {
                emit(DesktopEvent::Shortcut(item.id));
                break;
            }
        return true;
    }
    if (value == ffi::msg_tray) {
        if (tray_ && ffi::tray_select(lparam))
            emit(DesktopEvent::TrayAction(0));
        if (tray_ && !tracking_ && ffi::tray_menu(lparam) && !tray_->menu.items.is_empty() &&
            !queue_.lock().unwrap()->running) {
            const auto action = popup(tray_->menu, ffi::tray_point(wparam), true);
            if (action && tray_)
                emit(DesktopEvent::TrayAction(action));
            dispatch();
        }
        return true;
    }
    if (taskbar_created_ && value == taskbar_created_) {
        notification_icon_.reset();
        notification_id_ = 0;
        tray_icon_.reset();
        if (tray_) {
            if (auto applied = apply_tray(*tray_); !applied)
                emit(DesktopEvent::Service(DesktopService::Tray, 0, rstd::move(applied)));
        }
        return true;
    }
    if (value == ffi::msg_desktop) {
        refresh_appearance(false);
        dispatch();
        return true;
    }
    if (ffi::desktop_settings_changed(value))
        refresh_appearance(true);
    return false;
}

void Win32Desktop::close() {
    {
        auto queue = queue_.lock().unwrap();
        queue->closed = true;
        queue->pending.clear();
        queue->holds.clear();
        queue->screenshots.clear();
        queue->events.clear();
    }
    if (!polling_location_) {
        polling_location_ = true;
        location_.stop();
        polling_location_ = false;
    }
    if (tracking_)
        ffi::PopupMenu::cancel();
    dialog_.cancel();
    if (confirming_)
        ffi::PdfPrint::cancel(window_);
    if (dropping_)
        set_file_drop(false);
    for (const auto &item : shortcuts_)
        ffi::unregister_shortcut(window_, item.token);
    shortcuts_.clear();
    tray_icon_.remove();
    notification_icon_.remove();
    notification_id_ = 0;
    tray_ = None();
}

auto Win32Desktop::take_events() const -> Vec<DesktopEvent> {
    auto queue = queue_.lock().unwrap();
    queue->location.unread = false;
    for (auto &png : queue->screenshots)
        png.release();
    queue->screenshots.clear();
    return rstd::exchange(queue->events, Vec<DesktopEvent> {});
}
} // namespace vui::host::detail
