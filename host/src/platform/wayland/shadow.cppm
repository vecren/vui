module vui.host:platform.wayland.shadow;
import :platform.wayland.connection;
import :platform.wayland.ffi;
import :platform.linux.ffi;
import :window;
import vui.render;
import rstd;

namespace vui::host::detail {
using namespace rstd::prelude;

class WaylandShadow {
    static constexpr int margin = 80;
    static constexpr int vertical_offset = 12;
    struct Slice {
        ffi::wl_surface *surface {};
        ffi::wl_subsurface *subsurface {};
        ffi::wp_viewport *viewport {};
        ffi::wl_buffer *active_buffer {}, *inactive_buffer {};
        int row {}, column {};
    };
    Slice slices_[8];
    Option<Scalar> radius_;
    int width_ {}, height_ {}, x_ {}, y_ {};
    bool visible_ {}, active_ {};

    static auto opacity(int x, int y, int tile_width, int tile_height, float radius) -> float {
        using rstd::cmp::max;
        using rstd::cmp::min;
        struct Layer {
            float offset_y, sigma, opacity;
        };
        constexpr Layer breeze[] { { vertical_offset, 24, .8f }, { 6, 12, .2f } };
        constexpr float inset = 3;
        constexpr float inverse_sqrt_two = .70710678f;
        const auto half_width = float(tile_width - margin) - radius + .5f;
        const auto dx = __builtin_fabsf(float(x - tile_width)) - half_width;
        const auto px = max(0.f, dx);
        float remaining = 1;
        for (auto layer : breeze) {
            const auto dy = __builtin_fabsf(float(y - tile_height) - layer.offset_y) - (half_width + vertical_offset);
            const auto py = max(0.f, dy);
            const auto distance = __builtin_sqrtf(px * px + py * py) + min(0.f, max(dx, dy)) - radius;
            const auto coverage = .5f * __builtin_erfcf((distance + inset) * inverse_sqrt_two / layer.sigma);
            remaining *= 1 - coverage * layer.opacity;
        }
        return 1 - remaining;
    }

    static auto pixel(float alpha) -> rstd::uint32_t {
        return rstd::uint32_t(alpha * 255 + .5f) << 24;
    }

  public:
    WaylandShadow() = default;
    WaylandShadow(const WaylandShadow &) = delete;
    ~WaylandShadow() { close(); }

    void close() {
        for (auto &slice : slices_) {
            if (slice.viewport)
                ffi::viewport_destroy(slice.viewport);
            if (slice.subsurface)
                ffi::wl_subsurface_destroy(slice.subsurface);
            if (slice.surface)
                ffi::wl_surface_destroy(slice.surface);
            if (slice.active_buffer)
                ffi::wl_buffer_destroy(slice.active_buffer);
            if (slice.inactive_buffer)
                ffi::wl_buffer_destroy(slice.inactive_buffer);
            slice = {};
        }
        radius_ = None();
        width_ = height_ = 0;
        visible_ = active_ = false;
    }

  private:
    void open(ffi::wl_surface *parent, ffi::wl_compositor *compositor, ffi::wl_subcompositor *subcompositor,
              ffi::wp_viewporter *viewporter, ffi::wl_shm *shm, int tile_width, int tile_height, Scalar radius,
              ClientShadow style) {
        const auto atlas_bytes = ((2 * tile_width + 1) * (2 * tile_height + 1) - 1) * 4;
        const auto bytes = 2 * atlas_bytes;
        auto fd = ffi::create_shared_memory("vui-window-shadow");
        if (fd < 0)
            return;
        auto mapping = ffi::ftruncate(fd, bytes) == 0 ? ffi::map_shared_write(fd, bytes) : nullptr;
        if (!mapping || ffi::map_failed(mapping)) {
            ffi::close(fd);
            return;
        }
        auto pool = ffi::wl_shm_pool_create(shm, fd, bytes);
        ffi::close(fd);
        auto empty = ffi::wl_region_create(compositor);
        int index {}, offset {};
        const auto strength = style == ClientShadow::Subtle ? .65f : 1.f;
        const int widths[] { tile_width, 1, tile_width };
        const int heights[] { tile_height, 1, tile_height };
        const int xs[] { 0, tile_width, tile_width + 1 };
        const int ys[] { 0, tile_height, tile_height + 1 };
        bool created = pool && empty;
        for (int row = 0; row < 3 && created; ++row) {
            for (int column = 0; column < 3; ++column) {
                if (row == 1 && column == 1)
                    continue;
                auto &slice = slices_[index++];
                slice.row = row;
                slice.column = column;
                const auto width = widths[column], height = heights[row];
                auto *active = static_cast<rstd::uint32_t *>(mapping) + offset / 4;
                auto *inactive = active + atlas_bytes / 4;
                for (int y = 0; y < height; ++y) {
                    for (int x = 0; x < width; ++x) {
                        const auto alpha =
                            strength * opacity(xs[column] + x, ys[row] + y, tile_width, tile_height, float(radius));
                        *active++ = pixel(alpha);
                        *inactive++ = pixel(alpha * .5f);
                    }
                }
                slice.active_buffer = ffi::wl_shm_argb_buffer(pool, offset, width, height);
                slice.inactive_buffer = ffi::wl_shm_argb_buffer(pool, offset + atlas_bytes, width, height);
                offset += width * height * 4;
                slice.surface = ffi::wl_compositor_create_surface(compositor);
                if (slice.surface) {
                    slice.viewport = ffi::viewport_create(viewporter, slice.surface);
                    slice.subsurface = ffi::wl_subsurface_create(subcompositor, slice.surface, parent);
                }
                created = slice.active_buffer && slice.inactive_buffer && slice.subsurface && slice.viewport;
                if (!created)
                    break;
                ffi::wl_surface_input_region(slice.surface, empty);
                ffi::wl_subsurface_place_below(slice.subsurface, parent);
            }
        }
        if (!created)
            close();
        if (empty)
            ffi::wl_region_destroy(empty);
        if (pool)
            ffi::wl_shm_pool_destroy(pool);
        ffi::munmap(mapping, bytes);
    }

  public:
    void prepare(WaylandConnection &connection, ffi::wl_surface *parent, int width, int height, Scalar radius,
                 ClientShadow style, bool visible, bool active, int x, int y) {
        if (style == ClientShadow::None)
            return;
        const int horizontal_inset = int(__builtin_ceil(radius));
        const int vertical_inset = horizontal_inset + vertical_offset;
        const int tile_width = margin + horizontal_inset;
        const int tile_height = margin + vertical_inset;
        visible = visible && width > 2 * horizontal_inset && height > 2 * vertical_inset;
        if (visible && (!radius_ || *radius_ != radius)) {
            close();
            connection.with_subsurface_globals([&](auto *compositor, auto *subcompositor, auto *viewporter, auto *shm) {
                open(parent, compositor, subcompositor, viewporter, shm, tile_width, tile_height, radius, style);
            });
            radius_ = Some(radius);
        }
        if (!slices_[0].active_buffer || (!visible && !visible_))
            return;
        const bool layout = visible && (!visible_ || width != width_ || height != height_ || x != x_ || y != y_);
        const bool attach = visible != visible_ || (visible && active != active_);
        if (!layout && !attach)
            return;
        width_ = width;
        height_ = height;
        x_ = x;
        y_ = y;
        const int xs[] { x - margin, x + horizontal_inset, x + width - horizontal_inset };
        const int ys[] { y - margin, y + vertical_inset, y + height - vertical_inset };
        const int horizontal[] { tile_width, width - 2 * horizontal_inset, tile_width };
        const int vertical[] { tile_height, height - 2 * vertical_inset, tile_height };
        for (auto &slice : slices_) {
            if (layout) {
                ffi::wl_subsurface_position(slice.subsurface, xs[slice.column], ys[slice.row]);
                ffi::viewport_destination(slice.viewport, horizontal[slice.column], vertical[slice.row]);
            }
            if (attach) {
                auto *buffer = active ? slice.active_buffer : slice.inactive_buffer;
                ffi::wl_surface_attach(slice.surface, visible ? buffer : nullptr);
            }
            if (visible)
                ffi::wl_surface_damage(slice.surface, horizontal[slice.column], vertical[slice.row]);
            ffi::wl_surface_commit(slice.surface);
        }
        visible_ = visible;
        active_ = active;
    }
};
} // namespace vui::host::detail
