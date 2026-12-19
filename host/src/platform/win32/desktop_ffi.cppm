module;
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <shellapi.h>

module vui.host:platform.win32.desktop_ffi;

namespace ffi {
inline constexpr UINT msg_desktop = WM_APP + 3;

inline auto desktop_settings_changed(UINT message) -> bool {
    return message == WM_SETTINGCHANGE || message == WM_THEMECHANGED || message == WM_SYSCOLORCHANGE ||
           message == WM_DWMCOLORIZATIONCOLORCHANGED;
}

struct DesktopSettings {
    int light { -1 }, accent { -1 }, contrast { -1 };
};

inline auto desktop_settings() -> DesktopSettings {
    DesktopSettings result;
    DWORD light {}, size = sizeof(light);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size) == ERROR_SUCCESS)
        result.light = light != 0;
    HIGHCONTRASTW contrast {};
    contrast.cbSize = sizeof(contrast);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0))
        result.contrast = (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
    DWORD accent {};
    BOOL opaque {};
    if (SUCCEEDED(DwmGetColorizationColor(&accent, &opaque)))
        result.accent = static_cast<int>(accent & 0xffffffu);
    return result;
}

enum class ShellResult { Success,
                         Cancelled,
                         Invalid,
                         Unavailable,
                         Failed };
enum class ShellTarget { Uri,
                         File,
                         Folder,
                         Reveal };

struct ShellApartment {
    const HRESULT status = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    auto available() const -> bool { return SUCCEEDED(status); }
    ~ShellApartment() {
        if (SUCCEEDED(status))
            CoUninitialize();
    }
};

inline auto open_shell_target(HWND owner, ShellTarget kind, const wchar_t *name) -> ShellResult {
    if (kind != ShellTarget::Uri) {
        const auto attributes = GetFileAttributesW(name);
        if (attributes == INVALID_FILE_ATTRIBUTES)
            return ShellResult::Failed;
        if (kind == ShellTarget::Reveal) {
            PIDLIST_ABSOLUTE item {};
            if (FAILED(SHParseDisplayName(name, nullptr, &item, 0, nullptr)))
                return ShellResult::Failed;
            const auto status = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
            CoTaskMemFree(item);
            return SUCCEEDED(status) ? ShellResult::Success : ShellResult::Failed;
        }
        if (bool(attributes & FILE_ATTRIBUTE_DIRECTORY) != (kind == ShellTarget::Folder))
            return ShellResult::Invalid;
    }
    SHELLEXECUTEINFOW info {};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.hwnd = owner;
    info.lpVerb = L"open";
    info.lpFile = name;
    info.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&info))
        return ShellResult::Success;
    return GetLastError() == ERROR_CANCELLED ? ShellResult::Cancelled : ShellResult::Failed;
}

using ShellFilter = COMDLG_FILTERSPEC;

struct ShellChooser {
    bool save {}, folders {}, multiple {};
    const wchar_t *title {}, *accept_label {}, *name {}, *folder {};
    UINT filter_count {};
    const ShellFilter *filters {};
};

template <class T>
struct ShellRef {
    T *ptr {};
    ShellRef() = default;
    ShellRef(const ShellRef &) = delete;
    auto operator=(const ShellRef &) -> ShellRef & = delete;
    ~ShellRef() {
        if (ptr)
            ptr->Release();
    }
};

class ShellDialog {
    IFileDialog *active_ {};

    template <class Receive>
    static auto receive(IShellItem *item, Receive &sink) -> bool {
        PWSTR path {};
        if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
            return false;
        const bool accepted = sink(path);
        CoTaskMemFree(path);
        return accepted;
    }

  public:
    void cancel() {
        if (auto *dialog = active_) {
            active_ = nullptr;
            (void)dialog->Close(HRESULT_FROM_WIN32(ERROR_CANCELLED));
        }
    }

    template <class Ready, class Receive>
    auto show(HWND owner, const ShellChooser &options, Ready ready, Receive sink) -> ShellResult {
        ShellRef<IFileOpenDialog> open;
        ShellRef<IFileSaveDialog> save;
        const auto made = options.save
                              ? CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&save.ptr))
                              : CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&open.ptr));
        if (FAILED(made))
            return ShellResult::Unavailable;
        IFileDialog *dialog = options.save ? static_cast<IFileDialog *>(save.ptr) : open.ptr;
        FILEOPENDIALOGOPTIONS flags {};
        if (FAILED(dialog->GetOptions(&flags)))
            return ShellResult::Failed;
        flags |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST;
        flags |= options.save ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST;
        if (options.folders)
            flags |= FOS_PICKFOLDERS;
        if (options.multiple)
            flags |= FOS_ALLOWMULTISELECT;
        if (FAILED(dialog->SetOptions(flags)) ||
            (options.title && FAILED(dialog->SetTitle(options.title))) ||
            (options.accept_label && FAILED(dialog->SetOkButtonLabel(options.accept_label))) ||
            (options.name && FAILED(dialog->SetFileName(options.name))) ||
            (options.filter_count && FAILED(dialog->SetFileTypes(options.filter_count, options.filters))))
            return ShellResult::Failed;
        if (options.folder) {
            ShellRef<IShellItem> folder;
            if (FAILED(SHCreateItemFromParsingName(options.folder, nullptr, IID_PPV_ARGS(&folder.ptr))) ||
                FAILED(dialog->SetFolder(folder.ptr)))
                return ShellResult::Failed;
        }
        if (!ready())
            return ShellResult::Cancelled;
        active_ = dialog;
        const auto status = dialog->Show(owner);
        active_ = nullptr;
        if (status == HRESULT_FROM_WIN32(ERROR_CANCELLED))
            return ShellResult::Cancelled;
        if (FAILED(status))
            return ShellResult::Failed;
        if (options.multiple) {
            ShellRef<IShellItemArray> items;
            DWORD count {};
            if (FAILED(open.ptr->GetResults(&items.ptr)) || FAILED(items.ptr->GetCount(&count)) || count == 0)
                return ShellResult::Failed;
            for (DWORD i = 0; i < count; ++i) {
                ShellRef<IShellItem> item;
                if (FAILED(items.ptr->GetItemAt(i, &item.ptr)) || !receive(item.ptr, sink))
                    return ShellResult::Failed;
            }
        } else {
            ShellRef<IShellItem> item;
            if (FAILED(dialog->GetResult(&item.ptr)) || !receive(item.ptr, sink))
                return ShellResult::Failed;
        }
        return ShellResult::Success;
    }
};
} // namespace ffi
