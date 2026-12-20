module vui.host:platform.x11.icon;
import :platform.linux.icon;
import :platform.x11.ffi.xlib;
import :window;
import vui.render;
import rstd;

using namespace rstd::prelude;

namespace vui::host::detail {
// _NET_WM_ICON stores straight-alpha 0xAARRGGBB, one pixel per CARDINAL.
auto straight_argb(rstd::uint32_t premultiplied) -> rstd::uint32_t {
    const auto alpha = premultiplied >> 24;
    if (!alpha)
        return 0;
    auto channel = [alpha](rstd::uint32_t value) {
        return rstd::cmp::min<rstd::uint32_t>((value * 255 + alpha / 2) / alpha, 255);
    };
    return (alpha << 24) | (channel((premultiplied >> 16) & 0xff) << 16) | (channel((premultiplied >> 8) & 0xff) << 8) |
           channel(premultiplied & 0xff);
}

// Appends one _NET_WM_ICON image: width, height, then size * size pixels row by row.
// Xlib passes format 32 properties as arrays of unsigned long.
auto append_net_wm_icon(Vec<unsigned long> &data, Index size, usize length, auto pixel) -> bool {
    const auto count = rstd::uint64_t(size) * size;
    if (!count || count != length.to_primitive() || count > (rstd::uint64_t(1) << 24))
        return false;
    data.push(size);
    data.push(size);
    for (usize i {}; i < length; i += usize(1))
        data.push(pixel(i));
    return true;
}

auto net_wm_icon_data(const WindowIcon &image, const gpu::Renderer *renderer) -> Vec<unsigned long> {
    Vec<unsigned long> data;
    rasterize_icon(image, renderer, [&](Index size, auto bytes) {
        (void)append_net_wm_icon(data, size, bytes.len() / usize(4), [bytes](usize i) {
            const auto offset = i * usize(4);
            return (rstd::uint32_t(bytes[offset + usize(3)].to_primitive()) << 24) | (rstd::uint32_t(bytes[offset].to_primitive()) << 16) |
                   (rstd::uint32_t(bytes[offset + usize(1)].to_primitive()) << 8) | rstd::uint32_t(bytes[offset + usize(2)].to_primitive());
        });
    });
    for (const auto &bitmap : image.bitmaps)
        (void)append_net_wm_icon(data, bitmap.size, bitmap.pixels.len(), [&](usize i) {
            return straight_argb(bitmap.pixels[i]);
        });
    return data;
}

void set_net_wm_icon(const ffi::XlibDispatch &api, ffi::Display *display, ffi::Window window, ffi::Atom atom,
                     const WindowIcon &image, const gpu::Renderer *renderer) {
    if (!atom)
        return;
    auto data = net_wm_icon_data(image, renderer);
    if (data.is_empty())
        return;
    api.XChangeProperty(display, window, atom, ffi::XA_CARDINAL, 32, ffi::PropModeReplace, reinterpret_cast<const unsigned char *>(data.as_slice().as_raw_ptr()), int(data.len().to_primitive()));
}
} // namespace vui::host::detail
