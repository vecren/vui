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
using OpenUriResult = Result<empty, DesktopPortalError>;
class DesktopEvent {
    RSTD_ENUM(DesktopEvent,
              (Appearance, (DesktopAppearanceResult result;)),
              (Files, (Serial request; FileChooserResult result;)),
              (Uri, (Serial request; OpenUriResult result;)))
};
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
