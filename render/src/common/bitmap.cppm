export module vui.render:common.bitmap;
import vui;
import licolor;
import rstd;

using namespace rstd::prelude;

export namespace vui {
// Top-down tightly packed RGBA8, straight alpha and sRGB color channels.
class Bitmap {
    licolor::PixelBuffer pixels_;
    explicit Bitmap(licolor::PixelBuffer pixels) : pixels_(rstd::move(pixels)) {}

  public:
    static auto make(PixelSize size, usize max_bytes = usize(256 * 1024 * 1024))
        -> Result<Bitmap, licolor::PixelError> {
        auto buffer = licolor::PixelBuffer::make(u32(size.width), u32(size.height), licolor::PixelFormat::Rgba8, max_bytes);
        if (!buffer)
            return Err(buffer.unwrap_err());
        return Ok(Bitmap(buffer.unwrap()));
    }

    auto width() const -> Index { return pixels_.width().to_primitive(); }
    auto height() const -> Index { return pixels_.height().to_primitive(); }
    auto size() const -> PixelSize { return { width(), height() }; }
    auto stride() const -> usize { return pixels_.stride(); }
    auto view() const & -> licolor::PixelView { return pixels_.view(); }
    auto view() const && -> licolor::PixelView = delete;
    auto bytes() const & -> slice<u8> { return pixels_.bytes(); }
    auto bytes() const && -> slice<u8> = delete;
    auto bytes_mut() & -> mut_ref<u8[]> { return pixels_.bytes_mut().as_mut_ref(); }
    auto data() & -> unsigned char * { return reinterpret_cast<unsigned char *>(bytes_mut().as_raw_ptr()); }
    auto data() const & -> const unsigned char * { return reinterpret_cast<const unsigned char *>(bytes().as_raw_ptr()); }
    auto data() const && -> const unsigned char * = delete;

    auto into_image(Scalar density = 1) && -> Result<ImageData, ImageError> {
        auto buffer = rstd::move(pixels_);
        return ImageData::rgba8_srgb_owned(buffer.width().to_primitive(), buffer.height().to_primitive(),
            rstd::bytes::Bytes::from_vec(rstd::move(buffer).into_bytes()), density);
    }
};
}
