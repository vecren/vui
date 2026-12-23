// A minimal embedder for vui applications opened with ApplicationOptions::embed_socket.
//
//   vui-embed-viewer [options] -- program [arguments...]
//
// The viewer listens on a Unix socket, starts the program with VUI_EMBED_SOCKET set (and with
// every "{socket}" argument replaced by the socket path), shows its DMA-BUF frames in a Wayland
// window and forwards pointer, keyboard and focus input. The frames are copied through a CPU
// mapping to stay independent of any GPU API; a real embedder imports them with EGL or Vulkan.
//
// Options:
//   --size WxH          initial logical size (default 800x600)
//   --scale N           scale in 1/120 steps (default 120)
//   --headless          run without a window and drive the program with the actions below
//   --snapshot PREFIX   headless: write PREFIX-N.ppm after start and after every action
//   --click X,Y         headless: click the primary button at a logical position
//   --type TEXT         headless: type ASCII text as key presses
//   --resize WxH        headless: configure a new logical size
//   --wait MS           headless: let the program run for MS milliseconds, then snapshot
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include "xdg-shell-client-protocol.h"
#include "xdg-shell-protocol.inc"
import vui.host;

extern char **environ;

namespace {
namespace embed = vui::host::embed;

struct Action {
    enum Kind { Click,
                Type,
                Resize,
                Wait } kind;
    float x, y;
    const char *text;
};

struct Buffers {
    unsigned generation, count, width, height;
    unsigned stride[embed::max_buffers], offset[embed::max_buffers];
    unsigned long long size[embed::max_buffers];
    int fd[embed::max_buffers] { -1, -1, -1, -1 };
    void *map[embed::max_buffers] {};
};

struct ShmBuffer {
    wl_buffer *buffer;
    void *pixels;
    unsigned width, height;
    bool busy;
};

struct Viewer {
    int socket = -1;
    pid_t child = -1;
    unsigned width = 800, height = 600, scale_120 = 120;
    bool headless {}, running = true;
    Buffers buffers {};
    // The latest frame as tightly packed RGBA.
    unsigned char *frame {};
    unsigned frame_width {}, frame_height {};
    unsigned long long frames {};
    const char *snapshot {};
    unsigned snapshots {};
    Action actions[64];
    unsigned action_count {};
    // Wayland.
    wl_display *display {};
    wl_compositor *compositor {};
    wl_shm *shm {};
    xdg_wm_base *wm_base {};
    wl_seat *seat {};
    wl_pointer *pointer {};
    wl_keyboard *keyboard {};
    wl_surface *surface {};
    xdg_surface *xdg {};
    xdg_toplevel *toplevel {};
    ShmBuffer shm_buffers[2] {};
    bool configured {}, dirty {};
    float pointer_x {}, pointer_y {};
    unsigned modifiers {};
    xkb_context *xkb {};
    xkb_keymap *keymap {};
    xkb_state *keys {};
};

auto now_ms() -> long long {
    timespec time {};
    clock_gettime(CLOCK_MONOTONIC, &time);
    return time.tv_sec * 1000LL + time.tv_nsec / 1000000;
}

template <class T>
void send(Viewer &viewer, const T &message) {
    if (viewer.socket >= 0 && ::send(viewer.socket, &message, sizeof(T), MSG_NOSIGNAL) < 0)
        viewer.socket = -1;
}

void configure(Viewer &viewer) {
    embed::Configure message;
    message.width = viewer.width;
    message.height = viewer.height;
    message.scale_120 = viewer.scale_120;
    send(viewer, message);
}

void pointer_event(Viewer &viewer, embed::PointerAction action, unsigned button = 0, float dx = 0, float dy = 0) {
    embed::Pointer message;
    message.action = action;
    message.button = button;
    message.modifiers = viewer.modifiers;
    message.x = viewer.pointer_x;
    message.y = viewer.pointer_y;
    message.delta_x = dx;
    message.delta_y = dy;
    message.unit = embed::WheelUnit::Pixels;
    send(viewer, message);
}

void key_event(Viewer &viewer, bool pressed, unsigned keysym, const char *text, unsigned length) {
    embed::Key message;
    message.pressed = pressed;
    message.keysym = keysym;
    message.modifiers = viewer.modifiers;
    if (length <= sizeof(message.text)) {
        memcpy(message.text, text, length);
        message.text_length = length;
    }
    send(viewer, message);
}

void close_buffers(Buffers &buffers) {
    for (unsigned i {}; i < embed::max_buffers; ++i) {
        if (buffers.map[i])
            munmap(buffers.map[i], buffers.size[i]);
        if (buffers.fd[i] >= 0)
            close(buffers.fd[i]);
        buffers.map[i] = nullptr;
        buffers.fd[i] = -1;
    }
}

auto write_snapshot(Viewer &viewer) -> bool {
    if (!viewer.snapshot || !viewer.frame)
        return false;
    char path[4096];
    snprintf(path, sizeof(path), "%s-%u.ppm", viewer.snapshot, viewer.snapshots++);
    FILE *file = fopen(path, "wb");
    if (!file)
        return false;
    fprintf(file, "P6\n%u %u\n255\n", viewer.frame_width, viewer.frame_height);
    for (unsigned i {}; i < viewer.frame_width * viewer.frame_height; ++i)
        fwrite(viewer.frame + i * 4, 1, 3, file);
    fclose(file);
    fprintf(stderr, "viewer: wrote %s (%ux%u, frame %llu)\n", path, viewer.frame_width, viewer.frame_height, viewer.frames);
    return true;
}

// Copies a premultiplied RGBA frame into a wl_shm ARGB8888 buffer (B, G, R, A in memory).
void present(Viewer &viewer) {
    if (viewer.headless || !viewer.configured || !viewer.frame)
        return;
    ShmBuffer *target {};
    for (auto &candidate : viewer.shm_buffers)
        if (!candidate.busy && (!target || candidate.buffer))
            target = &candidate;
    if (!target) {
        viewer.dirty = true;
        return;
    }
    if (!target->buffer || target->width != viewer.frame_width || target->height != viewer.frame_height) {
        if (target->buffer) {
            wl_buffer_destroy(target->buffer);
            munmap(target->pixels, target->width * target->height * 4);
        }
        const unsigned size = viewer.frame_width * viewer.frame_height * 4;
        int fd = memfd_create("vui-embed-viewer", MFD_CLOEXEC);
        if (fd < 0 || ftruncate(fd, size) < 0)
            return;
        target->pixels = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        auto *pool = wl_shm_create_pool(viewer.shm, fd, int(size));
        target->buffer = wl_shm_pool_create_buffer(pool, 0, int(viewer.frame_width), int(viewer.frame_height), int(viewer.frame_width * 4), WL_SHM_FORMAT_ARGB8888);
        wl_shm_pool_destroy(pool);
        close(fd);
        target->width = viewer.frame_width;
        target->height = viewer.frame_height;
        static const wl_buffer_listener listener { [](void *data, wl_buffer *) {
            static_cast<ShmBuffer *>(data)->busy = false;
        } };
        wl_buffer_add_listener(target->buffer, &listener, target);
    }
    auto *out = static_cast<unsigned char *>(target->pixels);
    for (unsigned i {}; i < viewer.frame_width * viewer.frame_height; ++i) {
        out[i * 4 + 0] = viewer.frame[i * 4 + 2];
        out[i * 4 + 1] = viewer.frame[i * 4 + 1];
        out[i * 4 + 2] = viewer.frame[i * 4 + 0];
        out[i * 4 + 3] = viewer.frame[i * 4 + 3];
    }
    target->busy = true;
    wl_surface_set_buffer_scale(viewer.surface, 1);
    wl_surface_attach(viewer.surface, target->buffer, 0, 0);
    wl_surface_damage_buffer(viewer.surface, 0, 0, int(viewer.frame_width), int(viewer.frame_height));
    wl_surface_commit(viewer.surface);
    viewer.dirty = false;
}

void read_frame(Viewer &viewer, const embed::Frame &message) {
    auto &buffers = viewer.buffers;
    const unsigned slot = message.slot;
    if (message.generation != buffers.generation || slot >= buffers.count || buffers.fd[slot] < 0)
        return;
    if (!buffers.map[slot]) {
        void *map = mmap(nullptr, buffers.size[slot], PROT_READ, MAP_SHARED, buffers.fd[slot], 0);
        if (map == MAP_FAILED) {
            fprintf(stderr, "viewer: cannot map buffer %u: %s\n", slot, strerror(errno));
            return;
        }
        buffers.map[slot] = map;
    }
    if (viewer.frame_width != buffers.width || viewer.frame_height != buffers.height) {
        free(viewer.frame);
        viewer.frame = static_cast<unsigned char *>(malloc(buffers.width * buffers.height * 4));
        viewer.frame_width = buffers.width;
        viewer.frame_height = buffers.height;
    }
    dma_buf_sync sync { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    (void)ioctl(buffers.fd[slot], DMA_BUF_IOCTL_SYNC, &sync);
    auto *source = static_cast<const unsigned char *>(buffers.map[slot]) + buffers.offset[slot];
    for (unsigned row {}; row < buffers.height; ++row)
        memcpy(viewer.frame + row * buffers.width * 4, source + row * buffers.stride[slot], buffers.width * 4);
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    (void)ioctl(buffers.fd[slot], DMA_BUF_IOCTL_SYNC, &sync);
    // The copy is complete, so the application may draw into the slot again.
    embed::Release release;
    release.generation = message.generation;
    release.slot = slot;
    send(viewer, release);
    ++viewer.frames;
    present(viewer);
}

void receive(Viewer &viewer) {
    for (;;) {
        alignas(8) unsigned char packet[512];
        iovec vector { packet, sizeof(packet) };
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * embed::max_buffers)] {};
        msghdr header {};
        header.msg_iov = &vector;
        header.msg_iovlen = 1;
        header.msg_control = control;
        header.msg_controllen = sizeof(control);
        long size = recvmsg(viewer.socket, &header, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
        if (size < 0 && (errno == EAGAIN || errno == EINTR))
            return;
        if (size <= 0) {
            fprintf(stderr, "viewer: application disconnected\n");
            viewer.socket = -1;
            viewer.running = false;
            return;
        }
        int fds[embed::max_buffers] { -1, -1, -1, -1 };
        unsigned fd_count {};
        for (auto *item = CMSG_FIRSTHDR(&header); item; item = CMSG_NXTHDR(&header, item))
            if (item->cmsg_level == SOL_SOCKET && item->cmsg_type == SCM_RIGHTS) {
                const unsigned count = (item->cmsg_len - CMSG_LEN(0)) / sizeof(int);
                for (unsigned i {}; i < count; ++i) {
                    int fd;
                    memcpy(&fd, CMSG_DATA(item) + i * sizeof(int), sizeof(int));
                    if (fd_count < embed::max_buffers)
                        fds[fd_count++] = fd;
                    else
                        close(fd);
                }
            }
        embed::Message type;
        memcpy(&type, packet, sizeof(type));
        if (type == embed::Message::Buffers && size_t(size) >= sizeof(embed::Buffers)) {
            embed::Buffers message;
            memcpy(&message, packet, sizeof(message));
            close_buffers(viewer.buffers);
            viewer.buffers.generation = message.generation;
            viewer.buffers.count = message.count < fd_count ? message.count : fd_count;
            viewer.buffers.width = message.width;
            viewer.buffers.height = message.height;
            for (unsigned i {}; i < embed::max_buffers; ++i) {
                viewer.buffers.fd[i] = fds[i];
                viewer.buffers.stride[i] = message.stride[i];
                viewer.buffers.offset[i] = message.offset[i];
                viewer.buffers.size[i] = message.size[i];
            }
            fprintf(stderr, "viewer: buffers generation %u: %u x %ux%u fourcc %.4s modifier %llu stride %u\n", message.generation, message.count, message.width, message.height, reinterpret_cast<const char *>(&message.fourcc), static_cast<unsigned long long>(message.modifier), message.stride[0]);
            continue;
        }
        for (unsigned i {}; i < fd_count; ++i)
            close(fds[i]);
        if (type == embed::Message::Frame && size_t(size) >= sizeof(embed::Frame)) {
            embed::Frame message;
            memcpy(&message, packet, sizeof(message));
            read_frame(viewer, message);
        } else if (type == embed::Message::Cursor && size_t(size) >= sizeof(embed::Cursor)) {
            embed::Cursor message;
            memcpy(&message, packet, sizeof(message));
            fprintf(stderr, "viewer: cursor shape %u\n", unsigned(message.shape));
        } else if (type == embed::Message::TextInput && size_t(size) >= sizeof(embed::TextInput)) {
            embed::TextInput message;
            memcpy(&message, packet, sizeof(message));
            fprintf(stderr, "viewer: text input %s\n", message.active ? "active" : "inactive");
        }
    }
}

// Dispatches application messages until the deadline; returns false if the application left.
auto pump(Viewer &viewer, long long milliseconds) -> bool {
    const long long deadline = now_ms() + milliseconds;
    while (viewer.running && viewer.socket >= 0) {
        const long long left = deadline - now_ms();
        if (left <= 0)
            return true;
        pollfd descriptor { viewer.socket, POLLIN, 0 };
        if (poll(&descriptor, 1, int(left)) > 0)
            receive(viewer);
    }
    return false;
}

void run_headless(Viewer &viewer) {
    // Let the first frames and any image loading settle before the first snapshot.
    for (unsigned waited {}; viewer.running && !viewer.frames && waited < 100; ++waited)
        pump(viewer, 100);
    // A headless embedder stands for a focused window, so keyboard input reaches the program.
    embed::Focus focus;
    focus.focused = 1;
    send(viewer, focus);
    pump(viewer, 1500);
    write_snapshot(viewer);
    for (unsigned i {}; i < viewer.action_count && viewer.running; ++i) {
        const auto &action = viewer.actions[i];
        if (action.kind == Action::Click) {
            viewer.pointer_x = action.x;
            viewer.pointer_y = action.y;
            pointer_event(viewer, embed::PointerAction::Enter);
            pointer_event(viewer, embed::PointerAction::Move);
            pump(viewer, 50);
            pointer_event(viewer, embed::PointerAction::Down, 1);
            pump(viewer, 50);
            pointer_event(viewer, embed::PointerAction::Up, 1);
        } else if (action.kind == Action::Type) {
            for (const char *c = action.text; *c; ++c) {
                key_event(viewer, true, unsigned(*c), c, 1);
                key_event(viewer, false, unsigned(*c), nullptr, 0);
                pump(viewer, 20);
            }
        } else if (action.kind == Action::Wait) {
            pump(viewer, int(action.x));
        } else {
            viewer.width = unsigned(action.x);
            viewer.height = unsigned(action.y);
            configure(viewer);
        }
        pump(viewer, 1000);
        write_snapshot(viewer);
    }
    embed::Close close;
    send(viewer, close);
    pump(viewer, 2000);
}

// Wayland window.
void handle_global(void *data, wl_registry *registry, uint32_t name, const char *interface, uint32_t version);
const wl_registry_listener registry_listener { handle_global, [](void *, wl_registry *, uint32_t) {} };

const xdg_wm_base_listener wm_base_listener { [](void *, xdg_wm_base *base, uint32_t serial) {
    xdg_wm_base_pong(base, serial);
} };

const xdg_surface_listener surface_listener { [](void *data, xdg_surface *surface, uint32_t serial) {
    auto &viewer = *static_cast<Viewer *>(data);
    xdg_surface_ack_configure(surface, serial);
    viewer.configured = true;
    if (viewer.frame)
        present(viewer);
    else
        wl_surface_commit(viewer.surface);
} };

const xdg_toplevel_listener toplevel_listener {
    [](void *data, xdg_toplevel *, int32_t width, int32_t height, wl_array *) {
        auto &viewer = *static_cast<Viewer *>(data);
        if (width > 0 && height > 0 && (unsigned(width) != viewer.width || unsigned(height) != viewer.height)) {
            viewer.width = unsigned(width);
            viewer.height = unsigned(height);
            configure(viewer);
        }
    },
    [](void *data, xdg_toplevel *) {
        auto &viewer = *static_cast<Viewer *>(data);
        embed::Close message;
        send(viewer, message);
    },
    [](void *, xdg_toplevel *, int32_t, int32_t) {},
    [](void *, xdg_toplevel *, wl_array *) {},
};

auto button_number(uint32_t button) -> unsigned {
    switch (button) {
    case 0x110:
        return 1;
    case 0x112:
        return 2;
    case 0x111:
        return 3;
    case 0x113:
        return 8;
    case 0x114:
        return 9;
    default:
        return 0;
    }
}

const wl_pointer_listener pointer_listener {
    [](void *data, wl_pointer *, uint32_t, wl_surface *, wl_fixed_t x, wl_fixed_t y) {
        auto &viewer = *static_cast<Viewer *>(data);
        viewer.pointer_x = float(wl_fixed_to_double(x));
        viewer.pointer_y = float(wl_fixed_to_double(y));
        pointer_event(viewer, embed::PointerAction::Enter);
        pointer_event(viewer, embed::PointerAction::Move);
    },
    [](void *data, wl_pointer *, uint32_t, wl_surface *) {
        pointer_event(*static_cast<Viewer *>(data), embed::PointerAction::Leave);
    },
    [](void *data, wl_pointer *, uint32_t, wl_fixed_t x, wl_fixed_t y) {
        auto &viewer = *static_cast<Viewer *>(data);
        viewer.pointer_x = float(wl_fixed_to_double(x));
        viewer.pointer_y = float(wl_fixed_to_double(y));
        pointer_event(viewer, embed::PointerAction::Move);
    },
    [](void *data, wl_pointer *, uint32_t, uint32_t, uint32_t button, uint32_t state) {
        if (auto number = button_number(button))
            pointer_event(*static_cast<Viewer *>(data), state == WL_POINTER_BUTTON_STATE_PRESSED ? embed::PointerAction::Down : embed::PointerAction::Up, number);
    },
    [](void *data, wl_pointer *, uint32_t, uint32_t axis, wl_fixed_t value) {
        const float delta = float(wl_fixed_to_double(value));
        pointer_event(*static_cast<Viewer *>(data), embed::PointerAction::Wheel, 0, axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL ? delta : 0, axis == WL_POINTER_AXIS_VERTICAL_SCROLL ? delta : 0);
    },
    [](void *, wl_pointer *) {},
    [](void *, wl_pointer *, uint32_t) {},
    [](void *, wl_pointer *, uint32_t, uint32_t) {},
    [](void *, wl_pointer *, uint32_t, int32_t) {},
    [](void *, wl_pointer *, uint32_t, int32_t) {},
    [](void *, wl_pointer *, uint32_t, uint32_t) {},
};

const wl_keyboard_listener keyboard_listener {
    [](void *data, wl_keyboard *, uint32_t format, int32_t fd, uint32_t size) {
        auto &viewer = *static_cast<Viewer *>(data);
        if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
            close(fd);
            return;
        }
        void *map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
        close(fd);
        if (map == MAP_FAILED)
            return;
        auto *keymap = xkb_keymap_new_from_string(viewer.xkb, static_cast<const char *>(map), XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
        munmap(map, size);
        if (!keymap)
            return;
        if (viewer.keys)
            xkb_state_unref(viewer.keys);
        if (viewer.keymap)
            xkb_keymap_unref(viewer.keymap);
        viewer.keymap = keymap;
        viewer.keys = xkb_state_new(keymap);
    },
    [](void *data, wl_keyboard *, uint32_t, wl_surface *, wl_array *) {
        embed::Focus message;
        message.focused = 1;
        send(*static_cast<Viewer *>(data), message);
    },
    [](void *data, wl_keyboard *, uint32_t, wl_surface *) {
        embed::Focus message;
        message.focused = 0;
        send(*static_cast<Viewer *>(data), message);
    },
    [](void *data, wl_keyboard *, uint32_t, uint32_t, uint32_t key, uint32_t state) {
        auto &viewer = *static_cast<Viewer *>(data);
        if (!viewer.keys)
            return;
        const auto code = key + 8;
        const auto symbol = xkb_state_key_get_one_sym(viewer.keys, code);
        char text[32] {};
        int length = state == WL_KEYBOARD_KEY_STATE_PRESSED ? xkb_state_key_get_utf8(viewer.keys, code, text, sizeof(text)) : 0;
        if (length < 0 || length >= int(sizeof(text)))
            length = 0;
        key_event(viewer, state == WL_KEYBOARD_KEY_STATE_PRESSED, symbol, text, unsigned(length));
    },
    [](void *data, wl_keyboard *, uint32_t, uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group) {
        auto &viewer = *static_cast<Viewer *>(data);
        if (!viewer.keys)
            return;
        xkb_state_update_mask(viewer.keys, depressed, latched, locked, 0, 0, group);
        auto active = [&](const char *name) {
            return xkb_state_mod_name_is_active(viewer.keys, name, XKB_STATE_MODS_EFFECTIVE) > 0;
        };
        viewer.modifiers = (active(XKB_MOD_NAME_SHIFT) ? embed::modifier_shift : 0) |
                           (active(XKB_MOD_NAME_CTRL) ? embed::modifier_control : 0) |
                           (active(XKB_MOD_NAME_ALT) ? embed::modifier_alt : 0) |
                           (active(XKB_MOD_NAME_LOGO) ? embed::modifier_meta : 0);
    },
    [](void *, wl_keyboard *, int32_t, int32_t) {},
};

const wl_seat_listener seat_listener {
    [](void *data, wl_seat *seat, uint32_t capabilities) {
        auto &viewer = *static_cast<Viewer *>(data);
        if ((capabilities & WL_SEAT_CAPABILITY_POINTER) && !viewer.pointer) {
            viewer.pointer = wl_seat_get_pointer(seat);
            wl_pointer_add_listener(viewer.pointer, &pointer_listener, &viewer);
        }
        if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) && !viewer.keyboard) {
            viewer.keyboard = wl_seat_get_keyboard(seat);
            wl_keyboard_add_listener(viewer.keyboard, &keyboard_listener, &viewer);
        }
    },
    [](void *, wl_seat *, const char *) {},
};

void handle_global(void *data, wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
    auto &viewer = *static_cast<Viewer *>(data);
    if (!strcmp(interface, wl_compositor_interface.name))
        viewer.compositor = static_cast<wl_compositor *>(wl_registry_bind(registry, name, &wl_compositor_interface, version < 4 ? version : 4));
    else if (!strcmp(interface, wl_shm_interface.name))
        viewer.shm = static_cast<wl_shm *>(wl_registry_bind(registry, name, &wl_shm_interface, 1));
    else if (!strcmp(interface, xdg_wm_base_interface.name)) {
        viewer.wm_base = static_cast<xdg_wm_base *>(wl_registry_bind(registry, name, &xdg_wm_base_interface, 1));
        xdg_wm_base_add_listener(viewer.wm_base, &wm_base_listener, &viewer);
    } else if (!strcmp(interface, wl_seat_interface.name) && !viewer.seat) {
        viewer.seat = static_cast<wl_seat *>(wl_registry_bind(registry, name, &wl_seat_interface, version < 5 ? version : 5));
        wl_seat_add_listener(viewer.seat, &seat_listener, &viewer);
    }
}

auto open_window(Viewer &viewer) -> bool {
    viewer.display = wl_display_connect(nullptr);
    if (!viewer.display)
        return false;
    viewer.xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    auto *registry = wl_display_get_registry(viewer.display);
    wl_registry_add_listener(registry, &registry_listener, &viewer);
    wl_display_roundtrip(viewer.display);
    if (!viewer.compositor || !viewer.shm || !viewer.wm_base)
        return false;
    viewer.surface = wl_compositor_create_surface(viewer.compositor);
    viewer.xdg = xdg_wm_base_get_xdg_surface(viewer.wm_base, viewer.surface);
    xdg_surface_add_listener(viewer.xdg, &surface_listener, &viewer);
    viewer.toplevel = xdg_surface_get_toplevel(viewer.xdg);
    xdg_toplevel_add_listener(viewer.toplevel, &toplevel_listener, &viewer);
    xdg_toplevel_set_title(viewer.toplevel, "vui embed viewer");
    xdg_toplevel_set_app_id(viewer.toplevel, "io.vui.EmbedViewer");
    wl_surface_commit(viewer.surface);
    wl_display_roundtrip(viewer.display);
    return true;
}

void run_window(Viewer &viewer) {
    while (viewer.running && viewer.socket >= 0) {
        while (wl_display_prepare_read(viewer.display) != 0)
            wl_display_dispatch_pending(viewer.display);
        wl_display_flush(viewer.display);
        pollfd descriptors[2] { { wl_display_get_fd(viewer.display), POLLIN, 0 }, { viewer.socket, POLLIN, 0 } };
        if (poll(descriptors, 2, viewer.dirty ? 16 : 1000) < 0 && errno != EINTR) {
            wl_display_cancel_read(viewer.display);
            break;
        }
        if (descriptors[0].revents & POLLIN)
            wl_display_read_events(viewer.display);
        else
            wl_display_cancel_read(viewer.display);
        if (wl_display_dispatch_pending(viewer.display) < 0)
            break;
        if (descriptors[1].revents & (POLLIN | POLLHUP))
            receive(viewer);
        if (viewer.dirty)
            present(viewer);
    }
}

auto parse_pair(const char *text, char separator, float &a, float &b) -> bool {
    char *end {};
    a = strtof(text, &end);
    if (!end || *end != separator)
        return false;
    b = strtof(end + 1, &end);
    return end && !*end;
}

auto usage() -> int {
    fprintf(stderr, "usage: vui-embed-viewer [--size WxH] [--scale N] [--headless] [--snapshot PREFIX]\n"
                    "                        [--click X,Y] [--type TEXT] [--resize WxH] [--wait MS] -- program [arguments...]\n");
    return 2;
}
} // namespace

int main(int argc, char **argv) {
    Viewer viewer;
    int command = -1;
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        auto value = [&]() -> const char * {
            return i + 1 < argc ? argv[++i] : nullptr;
        };
        float a, b;
        if (!strcmp(arg, "--")) {
            command = i + 1;
            break;
        } else if (!strcmp(arg, "--headless")) {
            viewer.headless = true;
        } else if (!strcmp(arg, "--size")) {
            auto text = value();
            if (!text || !parse_pair(text, 'x', a, b) || a < 1 || b < 1)
                return usage();
            viewer.width = unsigned(a);
            viewer.height = unsigned(b);
        } else if (!strcmp(arg, "--scale")) {
            auto text = value();
            if (!text)
                return usage();
            viewer.scale_120 = unsigned(atoi(text));
        } else if (!strcmp(arg, "--snapshot")) {
            viewer.snapshot = value();
        } else if (!strcmp(arg, "--wait") && viewer.action_count < 64) {
            auto text = value();
            if (!text || atoi(text) <= 0)
                return usage();
            viewer.actions[viewer.action_count++] = { Action::Wait, float(atoi(text)), 0, nullptr };
        } else if ((!strcmp(arg, "--click") || !strcmp(arg, "--resize") || !strcmp(arg, "--type")) && viewer.action_count < 64) {
            auto text = value();
            if (!text)
                return usage();
            auto &action = viewer.actions[viewer.action_count++];
            if (!strcmp(arg, "--type"))
                action = { Action::Type, 0, 0, text };
            else if (!parse_pair(text, !strcmp(arg, "--click") ? ',' : 'x', a, b))
                return usage();
            else
                action = { !strcmp(arg, "--click") ? Action::Click : Action::Resize, a, b, nullptr };
        } else {
            return usage();
        }
    }
    if (command < 0 || command >= argc)
        return usage();
    signal(SIGPIPE, SIG_IGN);

    const char *runtime = getenv("XDG_RUNTIME_DIR");
    char path[108];
    snprintf(path, sizeof(path), "%s/vui-embed-%d.sock", runtime ? runtime : "/tmp", int(getpid()));
    unlink(path);
    int listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    sockaddr_un address {};
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, path, strlen(path));
    if (listener < 0 || bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)) < 0 || listen(listener, 1) < 0) {
        fprintf(stderr, "viewer: cannot listen on %s: %s\n", path, strerror(errno));
        return 1;
    }
    if (!viewer.headless && !open_window(viewer)) {
        fprintf(stderr, "viewer: no Wayland compositor with wl_shm and xdg-shell\n");
        return 1;
    }

    char *arguments[256] {};
    for (int i = command, j = 0; i < argc && j < 255; ++i, ++j)
        arguments[j] = !strcmp(argv[i], "{socket}") ? path : argv[i];
    setenv("VUI_EMBED_SOCKET", path, 1);
    if (posix_spawnp(&viewer.child, arguments[0], nullptr, nullptr, arguments, environ) != 0) {
        fprintf(stderr, "viewer: cannot start %s\n", arguments[0]);
        return 1;
    }
    pollfd accept_wait { listener, POLLIN, 0 };
    if (poll(&accept_wait, 1, 30000) <= 0) {
        fprintf(stderr, "viewer: the application did not connect\n");
        kill(viewer.child, SIGTERM);
        return 1;
    }
    viewer.socket = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
    close(listener);
    unlink(path);
    configure(viewer);
    if (viewer.headless)
        run_headless(viewer);
    else
        run_window(viewer);
    int status {};
    for (int i {}; i < 50 && waitpid(viewer.child, &status, WNOHANG) == 0; ++i)
        usleep(100000);
    if (waitpid(viewer.child, &status, WNOHANG) == 0) {
        kill(viewer.child, SIGTERM);
        waitpid(viewer.child, &status, 0);
    }
    fprintf(stderr, "viewer: %llu frames, application exit status %d\n", viewer.frames, WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    close_buffers(viewer.buffers);
    free(viewer.frame);
    return viewer.frames ? 0 : 1;
}
