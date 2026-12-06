module vui.host:platform.wayland.toplevel_icon;
import :platform.linux.ffi;
import :platform.wayland.connection;
import :platform.wayland.ffi;
import :window;
import rstd;

using namespace rstd::prelude;

namespace vui::host::detail {
namespace {
auto icon_buffer(ffi::wl_shm *shm, const WindowIconBitmap &image) -> ffi::wl_buffer * {
    constexpr auto max_i32 = rstd::i32::MAX.to_primitive();
    const auto count = rstd::uint64_t(image.size) * image.size;
    if (!count || !image.scale || image.scale > Index(max_i32) || count != image.pixels.len().to_primitive() ||
        count > rstd::uint64_t(max_i32) / sizeof(rstd::uint32_t))
        return nullptr;

    const auto bytes = rstd::int32_t(count * sizeof(rstd::uint32_t));
    auto fd = ffi::create_shared_memory("vui-toplevel-icon");
    if (fd < 0)
        return nullptr;
    if (ffi::ftruncate(fd, bytes) != 0) {
        ffi::close(fd);
        return nullptr;
    }
    auto mapping = ffi::map_shared_write(fd, bytes);
    if (ffi::map_failed(mapping)) {
        ffi::close(fd);
        return nullptr;
    }
    auto *destination = static_cast<rstd::uint32_t *>(mapping);
    for (auto pixel : image.pixels)
        *destination++ = pixel;
    ffi::munmap(mapping, bytes);

    auto *pool = ffi::wl_shm_pool_create(shm, fd, bytes);
    ffi::close(fd);
    if (!pool)
        return nullptr;
    auto *buffer = ffi::wl_shm_argb_buffer(pool, 0, rstd::int32_t(image.size), rstd::int32_t(image.size));
    ffi::wl_shm_pool_destroy(pool);
    return buffer;
}
} // namespace

void set_toplevel_icon(WaylandConnection &connection, ffi::xdg_toplevel *toplevel, WindowIcon image) {
    const bool named = image.name && *image.name;
    if (!named && image.bitmaps.is_empty())
        return;
    auto *manager = connection.bind_toplevel_icon_manager();
    if (!manager)
        return;
    auto *icon = ffi::create_icon(manager);
    if (icon) {
        if (named)
            ffi::set_name(icon, image.name);
        Vec<ffi::wl_buffer *> buffers;
        if (!image.bitmaps.is_empty()) {
            connection.with_shm([&](auto *shm) {
                for (const auto &bitmap : image.bitmaps) {
                    if (auto *buffer = icon_buffer(shm, bitmap)) {
                        ffi::add_buffer(icon, buffer, rstd::int32_t(bitmap.scale));
                        buffers.push(rstd::move(buffer));
                    }
                }
            });
        }
        if (named || !buffers.is_empty())
            ffi::set_icon(manager, toplevel, icon);
        ffi::destroy(icon);
        for (auto *buffer : buffers)
            ffi::wl_buffer_destroy(buffer);
    }
    ffi::destroy_manager(manager);
}
} // namespace vui::host::detail
