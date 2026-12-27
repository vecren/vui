module vui.host;
import :desktop;
import :platform.win32.desktop;
import :platform.win32.desktop_ffi;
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

auto file_uri(const wchar_t *path) -> Option<String> {
    Vec<u16> units;
    for (; *path; ++path)
        units.push(u16(*path));
    auto storage = rstd::os::windows::ffi::OsStringExt::from_wide(units.as_slice());
    auto text = storage.as_os_str().to_str();
    if (!text)
        return None();
    auto name = *text;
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

auto Win32Desktop::run(const Request &request) -> DesktopEvent {
    if (request.chooser)
        return DesktopEvent::Files(request.id, choose(*request.chooser));
    const auto result = ffi::open_shell_target(window_, request.target, request.name.as_slice().as_raw_ptr());
    if (result != ffi::ShellResult::Success)
        return DesktopEvent::Uri(request.id, Err(shell_error(result)));
    return DesktopEvent::Uri(request.id, Ok(empty {}));
}

auto Win32Desktop::post() const -> bool {
    return ffi::PostMessageW(window_, ffi::msg_desktop, 0, 0) != 0;
}

auto Win32Desktop::enqueue(Request request) const -> Result<empty, DesktopPortalError> {
    if (!request.id)
        return Err(DesktopPortalError::InvalidArgument);
    auto queue = queue_.lock().unwrap();
    if (!shell_ready_ || queue->closed)
        return Err(DesktopPortalError::Unavailable);
    if (queue->running == request.id ||
        queue->pending.len() + queue->events.len() + usize(queue->running != 0) >= usize(64))
        return Err(DesktopPortalError::Busy);
    for (const auto &pending : queue->pending)
        if (pending.id == request.id)
            return Err(DesktopPortalError::Busy);
    for (const auto &event : queue->events)
        if ((event.is_Files() && event.as_Files().request == request.id) ||
            (event.is_Uri() && event.as_Uri().request == request.id))
            return Err(DesktopPortalError::Busy);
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
    if (queue->running == id) {
        if (!queue->picking || queue->cancelled || !post())
            return false;
        queue->cancelled = true;
        return true;
    }
    for (usize i {}; i < queue->pending.len(); ++i) {
        if (queue->pending[i].id != id)
            continue;
        auto request = queue->pending.remove(i);
        queue->events.push(request.chooser ? DesktopEvent::Files(id, Err(DesktopPortalError::Cancelled))
                                           : DesktopEvent::Uri(id, Err(DesktopPortalError::Cancelled)));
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
            } else if (!queue->pending.is_empty()) {
                next = Some(queue->pending.remove(usize()));
                queue->running = next->id;
                queue->picking = next->chooser.is_some();
            }
        }
        if (cancel)
            dialog_.cancel();
        if (!next)
            return;
        auto event = run(*next);
        auto queue = queue_.lock().unwrap();
        if (queue->closed)
            return;
        if (queue->cancelled)
            event = DesktopEvent::Files(next->id, Err(DesktopPortalError::Cancelled));
        queue->running = 0;
        queue->picking = queue->cancelled = false;
        queue->events.push(rstd::move(event));
        changed_->notify();
    }
}

auto Win32Desktop::message(ffi::UINT value) -> bool {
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
        queue->events.clear();
    }
    dialog_.cancel();
}

auto Win32Desktop::take_events() const -> Vec<DesktopEvent> {
    auto queue = queue_.lock().unwrap();
    return rstd::exchange(queue->events, Vec<DesktopEvent> {});
}
} // namespace vui::host::detail
