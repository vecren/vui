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
    // Native filesystem bytes. The portal client adds the trailing NUL.
    Vec<u8> current_folder;
    Vec<FileChooserFilter> filters;
};
struct OpenUriOptions {
    String uri = String::make();
    bool ask {};
};
using DesktopAppearanceResult = Result<DesktopColorScheme, DesktopPortalError>;
using FileChooserResult = Result<Vec<String>, DesktopPortalError>;
using OpenUriResult = Result<empty, DesktopPortalError>;
class DesktopEvent {
    RSTD_ENUM(DesktopEvent,
              (Appearance, (DesktopAppearanceResult result;)),
              (Files, (Serial request; FileChooserResult result;)),
              (Uri, (Serial request; OpenUriResult result;)))
};
} // namespace vui::host
