module vui.host:platform.wayland.toplevel_icon;
import :platform.linux.ffi;
import :platform.wayland.connection;
import :platform.wayland.ffi;
import :window;
import vui.render;
import rstd;
import licolor;

using namespace rstd::prelude;

namespace vui::host::detail {
namespace {
auto argb(licolor::Srgba8 pixel) -> rstd::uint32_t {
    const auto alpha = rstd::uint32_t(pixel.a.to_primitive());
    auto channel = [alpha](u8 value) { return (value.to_primitive() * alpha + 127) / 255; };
    return (alpha << 24) | (channel(pixel.r) << 16) | (channel(pixel.g) << 8) | channel(pixel.b);
}

auto icon_buffer(ffi::wl_shm *shm, Index size, usize length, auto pixel) -> ffi::wl_buffer * {
    constexpr auto max_i32 = rstd::i32::MAX.to_primitive();
    const auto count = rstd::uint64_t(size) * size;
    if (!count || count != length.to_primitive() || count > rstd::uint64_t(max_i32) / sizeof(rstd::uint32_t))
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
    for (usize i {}; i < length; i += usize(1))
        *destination++ = pixel(i);
    ffi::munmap(mapping, bytes);

    auto *pool = ffi::wl_shm_pool_create(shm, fd, bytes);
    ffi::close(fd);
    if (!pool)
        return nullptr;
    auto *buffer = ffi::wl_shm_argb_buffer(pool, 0, rstd::int32_t(size), rstd::int32_t(size));
    ffi::wl_shm_pool_destroy(pool);
    return buffer;
}
} // namespace

void set_toplevel_icon(WaylandConnection &connection, ffi::xdg_toplevel *toplevel, WindowIcon image,
                       const gpu::Renderer *renderer) {
    const bool named = image.name && *image.name;
    if (!named && image.bitmaps.is_empty() && !image.rasterize)
        return;
    auto *manager = connection.bind_toplevel_icon_manager();
    if (!manager)
        return;
    auto *icon = ffi::create_icon(manager);
    if (icon) {
        if (named)
            ffi::set_name(icon, image.name);
        Vec<ffi::wl_buffer *> buffers;
        if (image.rasterize) {
            gpu::Renderer offscreen;
            auto initialize = [&] {
                if (!renderer)
                    return offscreen.initialize().is_ok();
                auto session = renderer->device_session();
                return session && offscreen.initialize(session.unwrap()).is_ok();
            };
            if (initialize()) {
                constexpr Index sizes[] { 16, 24, 32, 48, 64, 128, 256 };
                for (auto size : sizes) {
                    auto bitmap = image.rasterize(offscreen, size);
                    if (!bitmap || bitmap->size() != PixelSize { size, size })
                        continue;
                    const auto bytes = bitmap->bytes();
                    auto pixel = [bytes](usize i) {
                        const auto offset = i * usize(4);
                        return argb(licolor::Srgba8 { bytes[offset], bytes[offset + usize(1)],
                                                     bytes[offset + usize(2)], bytes[offset + usize(3)] });
                    };
                    connection.with_shm([&](auto *shm) {
                        if (auto *buffer = icon_buffer(shm, size, bytes.len() / usize(4), pixel)) {
                            ffi::add_buffer(icon, buffer, 1);
                            if (size >= 32)
                                ffi::add_buffer(icon, buffer, 2);
                            buffers.push(rstd::move(buffer));
                        }
                    });
                }
            }
        }
        if (!image.bitmaps.is_empty()) {
            connection.with_shm([&](auto *shm) {
                for (const auto &bitmap : image.bitmaps) {
                    if (!bitmap.scale || bitmap.scale > Index(rstd::i32::MAX.to_primitive()))
                        continue;
                    if (auto *buffer = icon_buffer(shm, bitmap.size, bitmap.pixels.len(),
                                                   [&](usize i) { return bitmap.pixels[i]; })) {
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
