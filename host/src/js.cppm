export module vui.host.js;
#if LITO_FEAT_JS && !LITO_FEAT_WEBGPU && !__is_target_environment(android)
import vui.host;
import vui.host.desktop_compose;
import vui.js;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;
namespace cx = vui::compose;

export namespace vui::host {
inline const cx::CompositionLocal<Desktop> local_file_chooser { Desktop {} };
}

namespace vui::host {
namespace {
struct FileChooserNames {
    static constexpr auto describe(FileChooserMode *) {
        return js::NativeEnum<js::NativeCase<FileChooserMode::Open, "open">,
                              js::NativeCase<FileChooserMode::Directory, "directory">,
                              js::NativeCase<FileChooserMode::Save, "save">> {};
    }
    static constexpr auto describe(DesktopError *) {
        return js::NativeEnum<js::NativeCase<DesktopError::Unavailable, "unavailable">,
                              js::NativeCase<DesktopError::Unsupported, "unsupported">,
                              js::NativeCase<DesktopError::InvalidArgument, "invalidArgument">,
                              js::NativeCase<DesktopError::Busy, "busy">,
                              js::NativeCase<DesktopError::Cancelled, "cancelled">,
                              js::NativeCase<DesktopError::Failed, "failed">> {};
    }
};

using FileReport = cx::Action<void(Vec<String>, Option<DesktopError>)>;
using FileSlot = cx::ContentFor<cx::Action<bool()>>;

[[vui::compose]]
auto chooser_content(Desktop desktop, FileChooserMode mode, String title, String label, bool multiple,
                     FileReport report, FileSlot content) -> cx::Element {
    auto launcher = remember_file_chooser(desktop, cx::Key { "files"_str }, [report](FileChooserResult result) {
        if (result)
            report(result.unwrap(), None<DesktopError>());
        else
            report({}, Some(result.unwrap_err()));
    });
    return content.compose(cx::Key { "content"_str },
                           [launcher, mode, multiple, title = rstd::move(title), label = rstd::move(label)] {
                               return launcher.launch({ .mode = mode, .title = title.clone(), .multiple = multiple, .accept_label = label.clone() }).is_ok();
                           });
}

auto file_chooser(const js::NativeProps &input, cx::CompositionContext &scope) -> cx::Element {
    input.validate("FileChooser"_str, { "mode"_str, "title"_str, "multiple"_str, "acceptLabel"_str, "onResult"_str, "children"_str });
    auto mode = input.optional<FileChooserMode, FileChooserNames>("mode"_str).unwrap_or(FileChooserMode::Open);
    auto title = input.optional<String>("title"_str).unwrap_or(String::make());
    auto label = input.optional<String>("acceptLabel"_str).unwrap_or(String::make());
    auto multiple = input.boolean("multiple"_str);
    auto report = input.required<FileReport, void, FileChooserNames>("onResult"_str);
    auto content = input.required<FileSlot>("children"_str);
    auto desktop = cx::require(scope.read(local_file_chooser)).owned();
    return chooser_content(desktop, mode, rstd::move(title), rstd::move(label), multiple, report, content);
}
}
}

export namespace vui::host {
auto file_chooser_module() -> js::NativeModule {
    static const js::NativeComponent components[] { { "FileChooser"_str, file_chooser } };
    return { "vui/file-chooser"_str, slice<js::NativeComponent>::from_array(components) };
}
}
#endif
