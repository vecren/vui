module vui.host:platform.wayland.resize_border;
import :platform.wayland.connection;
import :platform.wayland.ffi;
import :platform.linux.ffi;
import :platform.linux.chrome;
import :window;
import rstd;

namespace vui::host::detail {
inline constexpr int resize_border_width = 6;
inline constexpr int resize_corner_extent = 16;
inline constexpr unsigned all_resize_edges = ChromeTop | ChromeBottom | ChromeLeft | ChromeRight;
inline constexpr unsigned resize_regions[] { ChromeTop, ChromeBottom, ChromeLeft, ChromeRight,
                                           ChromeTop | ChromeLeft, ChromeTop | ChromeRight,
                                           ChromeBottom | ChromeLeft, ChromeBottom | ChromeRight };

auto resize_region_bounds(unsigned edges, Size size, unsigned enabled) -> Rect {
    if ((edges & enabled) != edges || size.width <= 0 || size.height <= 0)
        return {};
    switch (edges) {
    case ChromeTop:
        return { 0, -resize_border_width, size.width, resize_border_width };
    case ChromeBottom:
        return { 0, size.height, size.width, resize_border_width };
    case ChromeLeft:
        return { -resize_border_width, 0, resize_border_width, size.height };
    case ChromeRight:
        return { size.width, 0, resize_border_width, size.height };
    case ChromeTop | ChromeLeft:
        return { -resize_corner_extent, -resize_corner_extent, resize_corner_extent, resize_corner_extent };
    case ChromeTop | ChromeRight:
        return { size.width, -resize_corner_extent, resize_corner_extent, resize_corner_extent };
    case ChromeBottom | ChromeLeft:
        return { -resize_corner_extent, size.height, resize_corner_extent, resize_corner_extent };
    case ChromeBottom | ChromeRight:
        return { size.width, size.height, resize_corner_extent, resize_corner_extent };
    default:
        return {};
    }
}

constexpr auto resize_insets(unsigned enabled) -> Insets {
    return { enabled & ChromeLeft ? Scalar(resize_corner_extent) : 0,
             enabled & ChromeTop ? Scalar(resize_corner_extent) : 0,
             enabled & ChromeRight ? Scalar(resize_corner_extent) : 0,
             enabled & ChromeBottom ? Scalar(resize_corner_extent) : 0 };
}

auto resize_region_edges(unsigned edges, Point local, Size size, unsigned enabled) -> unsigned {
    const auto region = resize_region_bounds(edges, size, enabled);
    if (!region.width || !region.height || !Rect { 0, 0, region.width, region.height }.contains(local))
        return 0;
    if ((edges & (ChromeTop | ChromeBottom)) && (edges & (ChromeLeft | ChromeRight)))
        return edges;
    const bool horizontal = edges == ChromeTop || edges == ChromeBottom;
    const auto position = horizontal ? local.x : local.y;
    const auto length = horizontal ? size.width : size.height;
    const auto corner = rstd::cmp::min(Scalar(resize_border_width), length / 2);
    if (position < corner)
        edges |= horizontal ? ChromeLeft : ChromeTop;
    else if (position >= length - corner)
        edges |= horizontal ? ChromeRight : ChromeBottom;
    return edges & enabled;
}

auto resize_edges_at(Point position, Size size, unsigned enabled) -> unsigned {
    if (!enabled || Rect { 0, 0, size.width, size.height }.contains(position))
        return 0;
    for (const auto edges : resize_regions) {
        const auto bounds = resize_region_bounds(edges, size, enabled);
        if (bounds.width > 0 && bounds.height > 0 && bounds.contains(position))
            return resize_region_edges(edges, { position.x - bounds.x, position.y - bounds.y }, size, enabled);
    }
    return 0;
}

class WaylandResizeBorder {
    struct Region {
        unsigned edges;
        ffi::wl_surface *surface {};
        ffi::wl_subsurface *subsurface {};
        ffi::wp_viewport *viewport {};
        ffi::wl_buffer *buffer {};
        Rect bounds;
    };
    Region regions_[sizeof resize_regions / sizeof *resize_regions] {};

  public:
    WaylandResizeBorder() {
        for (unsigned i = 0; i < sizeof resize_regions / sizeof *resize_regions; ++i)
            regions_[i].edges = resize_regions[i];
    }
    WaylandResizeBorder(const WaylandResizeBorder &) = delete;
    ~WaylandResizeBorder() { close(); }

    void open(WaylandConnection &connection, ffi::wl_surface *parent) {
        connection.with_subsurface_globals([&](auto *compositor, auto *subcompositor, auto *viewporter, auto *shm) {
            auto fd = ffi::create_shared_memory("vui-window-resize-border");
            if (fd < 0)
                return;
            // A fresh, zero-filled ARGB pixel supplies the transparent resize surfaces.
            auto *pool = ffi::ftruncate(fd, 4) == 0 ? ffi::wl_shm_pool_create(shm, fd, 4) : nullptr;
            ffi::close(fd);
            if (!pool)
                return;
            for (auto &region : regions_) {
                region.surface = ffi::wl_compositor_create_surface(compositor);
                if (region.surface) {
                    region.subsurface = ffi::wl_subsurface_create(subcompositor, region.surface, parent);
                    region.viewport = ffi::viewport_create(viewporter, region.surface);
                }
                region.buffer = ffi::wl_shm_argb_buffer(pool, 0, 1, 1);
                if (!region.subsurface || !region.viewport || !region.buffer) {
                    close();
                    break;
                }
                ffi::wl_subsurface_place_below(region.subsurface, parent);
            }
            ffi::wl_shm_pool_destroy(pool);
        });
    }

    void close() {
        for (auto &region : regions_) {
            if (region.viewport)
                ffi::viewport_destroy(region.viewport);
            if (region.subsurface)
                ffi::wl_subsurface_destroy(region.subsurface);
            if (region.surface)
                ffi::wl_surface_destroy(region.surface);
            if (region.buffer)
                ffi::wl_buffer_destroy(region.buffer);
            region = { region.edges };
        }
    }

    auto available() const -> bool { return regions_[0].surface != nullptr; }
    auto edges(ffi::wl_surface *surface) const -> unsigned {
        if (surface)
            for (const auto &region : regions_)
                if (region.surface == surface)
                    return region.edges;
        return 0;
    }

    void prepare(Size size, unsigned enabled) {
        if (!available())
            return;
        for (auto &region : regions_) {
            const auto next = resize_region_bounds(region.edges, size, enabled);
            if (region.bounds == next)
                continue;
            if (!next.width || !next.height) {
                ffi::wl_surface_attach(region.surface, nullptr);
            } else {
                ffi::wl_subsurface_position(region.subsurface, int(next.x), int(next.y));
                ffi::viewport_destination(region.viewport, int(next.width), int(next.height));
                if (!region.bounds.width || !region.bounds.height)
                    ffi::wl_surface_attach(region.surface, region.buffer);
                ffi::wl_surface_damage(region.surface, int(next.width), int(next.height));
            }
            ffi::wl_surface_commit(region.surface);
            region.bounds = next;
        }
    }
};
} // namespace vui::host::detail
