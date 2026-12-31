module;
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <shellapi.h>
#include <lmcons.h>
#include <sddl.h>
#include <shlwapi.h>
#include <wincodec.h>

module vui.host:platform.win32.desktop_ffi;

namespace ffi {
inline constexpr UINT msg_desktop = WM_APP + 3;
inline constexpr UINT msg_tray = WM_APP + 4;
inline constexpr UINT msg_files = WM_DROPFILES;
inline constexpr UINT msg_shortcut = WM_HOTKEY;
inline auto taskbar_created() -> UINT { return RegisterWindowMessageW(L"TaskbarCreated"); }

inline void accept_files(HWND window, bool enabled) { DragAcceptFiles(window, enabled); }

class FileDrop {
    HDROP drop_;

  public:
    explicit FileDrop(WPARAM value) : drop_(reinterpret_cast<HDROP>(value)) {}
    FileDrop(const FileDrop &) = delete;
    ~FileDrop() { DragFinish(drop_); }
    auto position(POINT &point) const -> bool { return DragQueryPoint(drop_, &point); }
    auto count() const -> UINT { return DragQueryFileW(drop_, 0xffffffff, nullptr, 0); }
    auto file(UINT i, wchar_t *buffer = nullptr, UINT size = 0) const -> UINT {
        return DragQueryFileW(drop_, i, buffer, size);
    }
};

enum class ShortcutStatus { Ok,
                            Busy,
                            Failed };
inline auto register_shortcut(HWND window, int token, unsigned key, bool shift, bool control, bool alt, bool meta)
    -> ShortcutStatus {
    const auto flags = MOD_NOREPEAT | (shift ? MOD_SHIFT : 0) | (control ? MOD_CONTROL : 0) |
                       (alt ? MOD_ALT : 0) | (meta ? MOD_WIN : 0);
    if (RegisterHotKey(window, token, flags, key))
        return ShortcutStatus::Ok;
    return GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED ? ShortcutStatus::Busy : ShortcutStatus::Failed;
}
inline auto unregister_shortcut(HWND window, int token) -> bool { return UnregisterHotKey(window, token); }

class PopupMenu {
    HMENU menu_ { CreatePopupMenu() };

  public:
    PopupMenu() = default;
    PopupMenu(const PopupMenu &) = delete;
    ~PopupMenu() {
        if (menu_)
            DestroyMenu(menu_);
    }
    auto append(UINT id, const wchar_t *text, bool enabled, bool checked) -> bool {
        const auto flags = !id ? MF_SEPARATOR : MF_STRING | (enabled ? 0 : MF_GRAYED) | (checked ? MF_CHECKED : 0);
        return menu_ && AppendMenuW(menu_, flags, id, text);
    }
    auto show(HWND window, POINT position, bool tray) -> UINT {
        if (!tray && !ClientToScreen(window, &position))
            return 0;
        SetForegroundWindow(window);
        const auto chosen = TrackPopupMenuEx(menu_, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, position.x, position.y, window, nullptr);
        // A notification-area popup needs a follow-up message to dismiss reliably.
        PostMessageW(window, WM_NULL, 0, 0);
        return chosen;
    }
    static void cancel() { EndMenu(); }
};

inline auto tray_select(LPARAM value) -> bool {
    return HIWORD(value) == 1 && (LOWORD(value) == NIN_SELECT || LOWORD(value) == NIN_KEYSELECT);
}
inline auto tray_menu(LPARAM value) -> bool {
    return HIWORD(value) == 1 && LOWORD(value) == WM_CONTEXTMENU;
}
inline auto tray_point(WPARAM value) -> POINT {
    return { static_cast<short>(LOWORD(value)), static_cast<short>(HIWORD(value)) };
}

class ShellIcon {
    NOTIFYICONDATAW data_ {};
    bool added_ {};

    auto add(HWND window, bool hidden, const wchar_t *icon = nullptr) -> bool {
        data_.cbSize = sizeof(data_);
        data_.hWnd = window;
        data_.uID = hidden ? 2 : 1;
        data_.uFlags = NIF_ICON | (hidden ? NIF_STATE : NIF_TIP | NIF_SHOWTIP | NIF_MESSAGE);
        data_.dwStateMask = data_.dwState = hidden ? NIS_HIDDEN : 0;
        data_.uCallbackMessage = msg_tray;
        data_.hIcon = icon ? LoadIconW(GetModuleHandleW(nullptr), icon) : nullptr;
        if (!data_.hIcon)
            data_.hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(window, GCLP_HICONSM));
        if (!data_.hIcon)
            data_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        if (added_ && Shell_NotifyIconW(NIM_MODIFY, &data_))
            return true;
        if (!Shell_NotifyIconW(NIM_ADD, &data_))
            return false;
        added_ = true;
        data_.uVersion = NOTIFYICON_VERSION_4;
        if (Shell_NotifyIconW(NIM_SETVERSION, &data_))
            return true;
        remove();
        return false;
    }

  public:
    auto tray(HWND window, const wchar_t *title, const wchar_t *icon) -> bool {
        lstrcpynW(data_.szTip, title, ARRAYSIZE(data_.szTip));
        return add(window, false, icon);
    }
    auto notify(HWND window, const wchar_t *title, const wchar_t *body) -> bool {
        if (!added_ && !add(window, true))
            return false;
        data_.uFlags = NIF_INFO;
        data_.dwInfoFlags = NIIF_INFO | NIIF_RESPECT_QUIET_TIME;
        lstrcpynW(data_.szInfoTitle, *body ? title : L"", ARRAYSIZE(data_.szInfoTitle));
        lstrcpynW(data_.szInfo, *body ? body : title, ARRAYSIZE(data_.szInfo));
        return Shell_NotifyIconW(NIM_MODIFY, &data_);
    }
    void reset() { added_ = false; }
    auto remove() -> bool {
        if (added_ && !Shell_NotifyIconW(NIM_DELETE, &data_))
            return false;
        reset();
        return true;
    }
};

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
    void reset() {
        if (auto value = ptr) {
            ptr = nullptr;
            value->Release();
        }
    }
    ~ShellRef() { reset(); }
};

struct ShellAccount {
    wchar_t name[UNLEN + 1] {};
    wchar_t *sid {};

    ShellAccount() = default;
    ShellAccount(const ShellAccount &) = delete;
    ~ShellAccount() { LocalFree(sid); }

    auto current() -> bool {
        HANDLE token {};
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
            return false;
        alignas(TOKEN_USER) BYTE storage[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE] {};
        DWORD bytes {};
        const bool ok = GetTokenInformation(token, TokenUser, storage, sizeof(storage), &bytes);
        CloseHandle(token);
        if (!ok)
            return false;
        auto user = reinterpret_cast<TOKEN_USER *>(storage)->User.Sid;
        wchar_t domain[DNLEN + 1] {};
        DWORD name_size = ARRAYSIZE(name), domain_size = ARRAYSIZE(domain);
        SID_NAME_USE type {};
        return LookupAccountSidW(nullptr, user, name, &name_size, domain, &domain_size, &type) &&
               ConvertSidToStringSidW(user, &sid);
    }
};

class PowerHold {
    HANDLE handle_ {};
    bool display_ {};

    void reset() {
        if (!handle_)
            return;
        if (display_)
            PowerClearRequest(handle_, PowerRequestDisplayRequired);
        PowerClearRequest(handle_, PowerRequestSystemRequired);
        CloseHandle(handle_);
        handle_ = nullptr;
    }

  public:
    PowerHold() = default;
    PowerHold(PowerHold &&other) noexcept { *this = static_cast<PowerHold &&>(other); }
    auto operator=(PowerHold &&other) noexcept -> PowerHold & {
        reset();
        handle_ = other.handle_;
        display_ = other.display_;
        other.handle_ = nullptr;
        return *this;
    }
    ~PowerHold() { reset(); }

    auto acquire(bool display, const wchar_t *reason) -> bool {
        REASON_CONTEXT context {};
        context.Version = POWER_REQUEST_CONTEXT_VERSION;
        context.Flags = POWER_REQUEST_CONTEXT_SIMPLE_STRING;
        context.Reason.SimpleReasonString = const_cast<wchar_t *>(reason ? reason : L"VUI");
        auto handle = PowerCreateRequest(&context);
        if (handle == INVALID_HANDLE_VALUE)
            return false;
        // DisplayRequired alone does not keep the system awake.
        if (!PowerSetRequest(handle, PowerRequestSystemRequired)) {
            CloseHandle(handle);
            return false;
        }
        handle_ = handle;
        if (display && !PowerSetRequest(handle_, PowerRequestDisplayRequired)) {
            reset();
            return false;
        }
        display_ = display;
        return true;
    }
};

class DesktopPng {
    wchar_t path_[MAX_PATH] {};
    bool owned_ {};

    auto write(UINT width, UINT height, BYTE *pixels) -> bool {
        GUID id {};
        const auto offset = GetTempPathW(ARRAYSIZE(path_), path_);
        if (!offset || offset > ARRAYSIZE(path_) - 43 || FAILED(CoCreateGuid(&id)) ||
            !StringFromGUID2(id, path_ + offset, 39))
            return false;
        lstrcatW(path_, L".png");
        ShellRef<IStream> stream;
        if (FAILED(SHCreateStreamOnFileEx(path_, STGM_WRITE | STGM_SHARE_EXCLUSIVE | STGM_FAILIFTHERE, FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &stream.ptr)))
            return false;
        owned_ = true;
        ShellRef<IWICImagingFactory> factory;
        ShellRef<IWICBitmapEncoder> encoder;
        ShellRef<IWICBitmapFrameEncode> frame;
        auto format = GUID_WICPixelFormat24bppBGR;
        const auto stride = (width * 3 + 3) & ~3u;
        return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory.ptr))) &&
               SUCCEEDED(factory.ptr->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder.ptr)) &&
               SUCCEEDED(encoder.ptr->Initialize(stream.ptr, WICBitmapEncoderNoCache)) &&
               SUCCEEDED(encoder.ptr->CreateNewFrame(&frame.ptr, nullptr)) && SUCCEEDED(frame.ptr->Initialize(nullptr)) &&
               SUCCEEDED(frame.ptr->SetSize(width, height)) && SUCCEEDED(frame.ptr->SetPixelFormat(&format)) &&
               IsEqualGUID(format, GUID_WICPixelFormat24bppBGR) &&
               SUCCEEDED(frame.ptr->WritePixels(height, stride, stride * height, pixels)) &&
               SUCCEEDED(frame.ptr->Commit()) && SUCCEEDED(encoder.ptr->Commit()) && SUCCEEDED(stream.ptr->Commit(0));
    }

  public:
    DesktopPng() = default;
    DesktopPng(DesktopPng &&other) noexcept : owned_(other.owned_) {
        lstrcpyW(path_, other.path_);
        other.owned_ = false;
    }
    ~DesktopPng() {
        if (owned_)
            DeleteFileW(path_);
    }
    auto path() const -> const wchar_t * { return path_; }
    void release() { owned_ = false; }

    auto capture() -> bool {
        const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN), height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (width <= 0 || height <= 0 || width > 67108864 / height)
            return false;
        auto screen = GetDC(nullptr);
        if (!screen)
            return false;
        BITMAPINFO info {};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 24;
        info.bmiHeader.biCompression = BI_RGB;
        void *pixels {};
        auto bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        auto target = CreateCompatibleDC(screen);
        auto previous = target && bitmap ? SelectObject(target, bitmap) : nullptr;
        const bool copied = previous && BitBlt(target, 0, 0, width, height, screen, GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN), SRCCOPY | CAPTUREBLT) && GdiFlush();
        if (previous)
            SelectObject(target, previous);
        if (target)
            DeleteDC(target);
        ReleaseDC(nullptr, screen);
        const bool saved = copied && write(width, height, static_cast<BYTE *>(pixels));
        if (bitmap)
            DeleteObject(bitmap);
        return saved;
    }
};

class PdfPrint {
    HANDLE file_ { INVALID_HANDLE_VALUE };
    wchar_t path_[MAX_PATH + 4] {};

    static auto local_pdf(const wchar_t *path) -> bool {
        const auto drive = path[0] | 32;
        if (drive < L'a' || drive > L'z' || path[1] != L':' || (path[2] != L'\\' && path[2] != L'/'))
            return false;
        for (auto p = path + 3; *p; ++p)
            if (*p == L':' || *p == L'"' || *p < L' ')
                return false;
        wchar_t root[] { path[0], L':', L'\\', L'\0' };
        const auto type = GetDriveTypeW(root);
        return (type == DRIVE_FIXED || type == DRIVE_REMOVABLE || type == DRIVE_RAMDISK || type == DRIVE_CDROM) &&
               lstrcmpiW(PathFindExtensionW(path), L".pdf") == 0;
    }

  public:
    PdfPrint() = default;
    PdfPrint(const PdfPrint &) = delete;
    ~PdfPrint() {
        if (file_ != INVALID_HANDLE_VALUE)
            CloseHandle(file_);
    }

    auto open(const wchar_t *path, void *header, DWORD size) -> ShellResult {
        if (!local_pdf(path))
            return ShellResult::Invalid;
        file_ = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_ == INVALID_HANDLE_VALUE)
            return ShellResult::Failed;
        const auto len = GetFinalPathNameByHandleW(file_, path_, ARRAYSIZE(path_), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (GetFileType(file_) != FILE_TYPE_DISK || len < 4 || len >= ARRAYSIZE(path_) ||
            StrCmpNW(path_, L"\\\\?\\", 4) || !local_pdf(path_ + 4))
            return ShellResult::Invalid;
        DWORD read {};
        if (!ReadFile(file_, header, size, &read, nullptr))
            return ShellResult::Failed;
        return read == size ? ShellResult::Success : ShellResult::Invalid;
    }
    auto confirm(HWND owner, const wchar_t *title) const -> ShellResult {
        wchar_t message[MAX_PATH + 80] = L"Send this PDF to the system print handler?\n\n";
        lstrcatW(message, path_ + 4);
        auto result = MessageBoxW(owner, message, title ? title : L"Print PDF", MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2);
        return result == IDOK ? ShellResult::Success : result == IDCANCEL ? ShellResult::Cancelled
                                                                          : ShellResult::Failed;
    }
    static void cancel(HWND owner) {
        auto popup = GetLastActivePopup(owner);
        if (popup && popup != owner && GetWindow(popup, GW_OWNER) == owner)
            PostMessageW(popup, WM_CLOSE, 0, 0);
    }
    auto submit(HWND owner) const -> ShellResult {
        SHELLEXECUTEINFOW info {};
        info.cbSize = sizeof(info);
        info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        info.hwnd = owner;
        info.lpVerb = L"print";
        info.lpFile = path_ + 4;
        info.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&info))
            return ShellResult::Success;
        const auto error = GetLastError();
        return error == ERROR_CANCELLED ? ShellResult::Cancelled : error == ERROR_NO_ASSOCIATION ? ShellResult::Unavailable
                                                                                                 : ShellResult::Failed;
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
