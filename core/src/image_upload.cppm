module;
#include <rstd/macro.hpp>
export module vui.image_upload;
import vui;
import rstd;
import licolor;

using namespace rstd::prelude;

namespace vui::image_upload {
export struct Level {
    Index width, height;
    rstd::bytes::Bytes pixels;
};

// Produces premultiplied RGBA8 for uncompressed destinations.
export auto premultiply_srgb(const ImageData &image, Index mip, Option<ImageRegionUpdate> region = {}) -> Result<Level, ImageError> {
    if (auto blocks = image.block_data()) {
        if (mip != 0 || region)
            return Err(ImageError::InvalidValue);
        const auto format = image.format() == ImageFormat::Bc1Srgb ? licolor::BcFormat::Bc1 : licolor::BcFormat::Bc3;
        const auto limit = usize(image.width()) * usize(image.height()) * usize(4);
        auto pixels = rstd_try(licolor::decode_bc_srgb(format, u32(image.width()), u32(image.height()), blocks->as_slice(), limit, image_allocator(ImageMemoryKind::Upload)),
                               Err(ImageError::Limit));
        return Ok(Level { image.width(), image.height(), rstd::bytes::Bytes::from_vec(rstd::move(pixels)) });
    }
    const auto level = rstd_try(image.mip_level(mip));
    const auto bytes = slice<u8>::from_raw_parts(reinterpret_cast<const byte *>(level.pixels.as_raw_ptr()), level.pixels.len());
    licolor::PixelView view { u32(level.width), u32(level.height), licolor::PixelFormat::Rgba8, usize(level.width) * usize(4), bytes };
    if (region)
        view = rstd_try(view.subview(u32(region->x), u32(region->y), u32(region->width), u32(region->height)),
                        Err(ImageError::InvalidValue));
    auto pixels = rstd_try(licolor::premultiply_srgba8(view, bytes.len(), image_allocator(ImageMemoryKind::Upload)),
                           Err(ImageError::Limit));
    return Ok(Level { view.width.to_primitive(), view.height.to_primitive(), rstd::bytes::Bytes::from_vec(rstd::move(pixels)) });
}

} // namespace vui::image_upload
