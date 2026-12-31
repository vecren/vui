#pragma once
#include <stddef.h>
#include <stdint.h>

namespace ffi {
struct MacosWindow;
enum class MacosDecoration { System, Client, Frameless };

enum class MacosEventKind {
    Move,
    Down,
    Up,
    Enter,
    Leave,
    Wheel,
    KeyDown,
    KeyUp,
    FocusGained,
    FocusLost,
    Close,
    Redraw
};
enum class MacosScrollPhase { Unknown, Begin, Update, End };
struct MacosEvent {
    MacosEventKind kind{};
    double x{}, y{}, delta_x{}, delta_y{}, timestamp{-1};
    uint16_t keycode{};
    int button{};
    unsigned modifiers{};
    bool repeat{}, precise{};
    MacosScrollPhase phase{};
    int momentum{-1};
};
struct MacosGeometry {
    double width{}, height{}, x{}, y{}, scale{1};
    uint32_t pixel_width{}, pixel_height{};
    bool minimized{}, suspended{}, fullscreen{}, maximized{};
};
struct MacosBytes {
    const char *data{""};
    size_t size{};
};
enum class MacosStatus { Success, Busy, InvalidArgument, Unsupported, Cancelled, Failed };
enum class MacosOpen { Uri, File, Folder, Reveal };
struct MacosPattern {
    MacosBytes value;
    bool mime{};
};
struct MacosFilter {
    MacosBytes label;
    size_t count{};
};
struct MacosChooser {
    bool save{}, directory{}, multiple{};
    MacosBytes title, accept_label, current_name, current_folder;
    const MacosFilter *filters{};
    size_t count{};
    const MacosPattern *patterns{};
};
struct MacosMenuItem {
    uint64_t action {};
    MacosBytes label;
    bool enabled {}, checked {};
};
struct MacosMenu {
    const MacosMenuItem *items {};
    size_t count {};
};
struct MacosAppearance {
    bool dark{}, high_contrast{}, has_accent{};
    uint32_t accent{};
};
struct MacosTextTransaction {
    uint64_t session{};
    MacosBytes commit, preedit;
    bool has_commit{}, has_preedit{}, has_cursor{};
    uint32_t anchor{}, cursor{};
    bool cursor_visible{true}, cursor_range{};
    uint32_t delete_before{}, delete_after{};
    bool has_expected{};
    uint64_t expected_text{};
    uint32_t expected_anchor{}, expected_cursor{};
};
struct MacosCapabilities {
    bool notifications {}, screenshot {}, print_pdf {}, camera {}, microphone {}, location {};
};
enum class MacosUpdate { Account, Screenshot, Inhibited, LocationStarted, Location, Finished };
struct MacosLocation {
    double latitude {}, longitude {}, accuracy {}, altitude {}, speed {}, heading {};
    bool has_altitude {};
    uint64_t timestamp_us {};
};
struct MacosDesktopUpdate {
    MacosUpdate kind;
    MacosStatus status {};
    MacosBytes value, name;
    MacosLocation location;
};
struct MacosCallbacks {
    void (*event)(void *, const MacosEvent &){};
    void (*geometry)(void *, const MacosGeometry &){};
    void (*text)(void *, const MacosTextTransaction &){};
    bool (*can_drag)(void *, double x, double y){};
    bool (*is_active)(const void *){};
    void (*appearance)(void *, MacosAppearance){};
    void (*files)(void *, uint64_t, MacosStatus, const MacosBytes *, size_t){};
    void (*opened)(void *, uint64_t, MacosStatus){};
    bool (*drop)(void *, double, double, const MacosBytes *, size_t) {};
    void (*tray)(void *, uint64_t) {};
    void (*menu)(void *, uint64_t, uint64_t) {};
    void (*shortcut)(void *, uint64_t) {};
    void (*desktop)(void *, uint64_t, const MacosDesktopUpdate &) {};
    void (*notification)(void *, uint64_t, MacosStatus) {};
};
struct MacosTextState {
    bool enabled{}, surrounding_present{}, reset{};
    uint64_t session{}, text{};
    MacosBytes surrounding;
    uint32_t anchor{}, cursor{};
    double x{}, y{}, width{}, height{};
};
struct MacosDisplay {
    uint64_t id{};
    double x{}, y{}, width{}, height{}, usable_x{}, usable_y{}, usable_width{}, usable_height{}, refresh_hz{};
    uint32_t pixel_width{}, pixel_height{};
};

bool macos_on_main_thread();
bool macos_post_empty_event();
void macos_drain_retired();
MacosWindow *macos_open(const char *title, uint32_t width, uint32_t height, MacosDecoration decoration, void *context,
                        MacosCallbacks callbacks);
// The owner stays alive until its native objects have been released on the main thread.
void macos_destroy(MacosWindow *window, void *owner, void (*destroy_owner)(void *));
void macos_deactivate(MacosWindow *window);
bool macos_pump(uint32_t milliseconds, const int *runtime_fds = nullptr, size_t count = 0);
bool macos_synchronize(MacosWindow *window);
const void *macos_metal_layer(const MacosWindow *window);
bool macos_resize(MacosWindow *window, uint32_t width, uint32_t height);
bool macos_set_minimum_size(MacosWindow *window, uint32_t width, uint32_t height);
bool macos_set_position(MacosWindow *window, double x, double y);
bool macos_set_fullscreen(MacosWindow *window, bool enabled);
bool macos_set_maximized(MacosWindow *window, bool enabled);
bool macos_minimize(MacosWindow *window);
bool macos_restore(MacosWindow *window);
bool macos_displays(MacosWindow *window, void *context, void (*emit)(void *, const MacosDisplay &));
bool macos_set_text_input(MacosWindow *window, const MacosTextState &state);
bool macos_write_clipboard(MacosWindow *window, MacosBytes text);
void macos_watch_appearance(MacosWindow *window);
MacosStatus macos_choose_files(MacosWindow *window, uint64_t request, const MacosChooser &options);
MacosStatus macos_open_item(MacosWindow *window, uint64_t request, MacosOpen action, MacosBytes value);
void macos_set_file_drop(MacosWindow *window, bool enabled);
MacosStatus macos_set_tray(MacosWindow *window, MacosBytes title, MacosBytes icon, MacosMenu menu);
void macos_remove_tray(MacosWindow *window);
MacosStatus macos_show_menu(MacosWindow *window, uint64_t request, double x, double y, MacosMenu menu);
MacosStatus macos_register_shortcut(MacosWindow *window, uint64_t shortcut, unsigned keycode, bool shift, bool control, bool alt, bool meta);
MacosStatus macos_unregister_shortcut(MacosWindow *window, uint64_t shortcut);
struct MacosNotifications {
    void *state {};
    MacosStatus send(void *context, void (*callback)(void *, uint64_t, MacosStatus), uint64_t request, MacosBytes title, MacosBytes body);
    MacosStatus remove(uint64_t id);
    void close();
};
MacosStatus macos_notify(MacosWindow *window, uint64_t request, MacosBytes title, MacosBytes body);
MacosCapabilities macos_capabilities();
MacosStatus macos_remove_notification(MacosWindow *window, uint64_t id);
MacosStatus macos_account(MacosWindow *window, uint64_t request);
MacosStatus macos_inhibit(MacosWindow *window, uint64_t request, bool suspend, bool idle, MacosBytes reason);
void macos_deliver_screenshots(MacosWindow *window);
MacosStatus macos_screenshot(MacosWindow *window, uint64_t request);
MacosStatus macos_print(MacosWindow *window, uint64_t request, MacosBytes title, MacosBytes pdf, int fd = -1);
MacosStatus macos_device(MacosWindow *window, uint64_t request, bool camera);
MacosStatus macos_location(MacosWindow *window, uint64_t request, unsigned accuracy, unsigned distance, unsigned seconds);
bool macos_cancel_request(MacosWindow *window, uint64_t request);
} // namespace ffi
