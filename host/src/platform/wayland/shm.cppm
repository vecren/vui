module vui.host:platform.wayland.shm;
import :platform.linux.ffi;
import :platform.wayland.ffi;
import rstd;
using namespace rstd::prelude;

namespace vui::host::detail {
class WaylandArgbBuffer {
    ffi::wl_buffer *buffer_ {};
    rstd::uint32_t *pixels_ {};
    rstd::int32_t bytes_ {};

  public:
    WaylandArgbBuffer() = default;
    WaylandArgbBuffer(const WaylandArgbBuffer &) = delete;
    auto operator=(const WaylandArgbBuffer &) -> WaylandArgbBuffer & = delete;
    ~WaylandArgbBuffer() {
        if (buffer_)
            ffi::wl_buffer_destroy(buffer_);
        if (pixels_)
            ffi::munmap(pixels_, bytes_);
    }

    auto create(ffi::wl_shm *shm, const char *name, rstd::uint32_t width, rstd::uint32_t height) -> bool {
        const auto count = rstd::uint64_t(width) * height;
        if (pixels_ || !count || count > i32::MAX.to_primitive() / sizeof(*pixels_))
            return false;
        bytes_ = rstd::int32_t(count * sizeof(*pixels_));
        auto fd = ffi::create_shared_memory(name);
        if (fd < 0)
            return false;
        if (ffi::ftruncate(fd, bytes_) == 0) {
            auto *mapping = ffi::map_shared_write(fd, bytes_);
            if (!ffi::map_failed(mapping)) {
                pixels_ = static_cast<rstd::uint32_t *>(mapping);
                if (auto *pool = ffi::wl_shm_pool_create(shm, fd, bytes_)) {
                    buffer_ = ffi::wl_shm_argb_buffer(pool, 0, rstd::int32_t(width), rstd::int32_t(height));
                    ffi::wl_shm_pool_destroy(pool);
                }
            }
        }
        ffi::close(fd);
        return buffer_ != nullptr;
    }
    auto pixels() -> rstd::uint32_t * { return pixels_; }
    auto buffer() const -> ffi::wl_buffer * { return buffer_; }
    auto release_buffer() -> ffi::wl_buffer * { return rstd::exchange(buffer_, nullptr); }
};
} // namespace vui::host::detail
