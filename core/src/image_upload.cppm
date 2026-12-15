module;
#include <rstd/macro.hpp>
export module vui.image_upload;
import vui;
import rstd;
import licolor;

using namespace rstd::prelude;

namespace vui::image_upload {
struct SrgbPremultiplication {
    unsigned char values[256 * 256];
    SrgbPremultiplication() {
        licolor::LinearSrgb decoded[256];
        for (unsigned channel {}; channel < 256; ++channel)
            decoded[channel] = licolor::to_linear(licolor::decode_srgba8({ u8(channel) }).color);
        for (unsigned alpha {}; alpha < 256; ++alpha)
            for (unsigned channel {}; channel < 256; ++channel) {
                const auto encoded = licolor::to_encoded(licolor::LinearSrgb { decoded[channel].r * f64(alpha / 255.0) });
                values[alpha * 256 + channel] = licolor::encode_srgba8({ encoded }).r.to_primitive();
            }
    }
};

export struct Level {
    Index width, height;
    rstd::bytes::Bytes pixels;
};

export auto premultiply_srgb(const ImageData &image, Index mip) -> Result<Level, ImageError> {
    const auto level = rstd_try(image.mip_level(mip));
    const auto pixels = level.pixels;
    static const SrgbPremultiplication conversion;
    auto output = rstd_try(rstd::bytes::BytesMut::try_with_capacity_in(
                               pixels.len(),
                               image_allocator(ImageMemoryKind::Upload)),
                           Err(ImageError::Limit));
    // The validated RGBA8 source guarantees that this fills the entire destination.
    [[unsafe]] {
        auto *destination = output.data();
        const auto *source = pixels.as_raw_ptr();
        for (rstd::size_t i {}; i < pixels.len().to_primitive(); i += 4) {
            const auto alpha = source[i + 3];
            for (unsigned channel {}; channel < 3; ++channel)
                destination[i + channel] = static_cast<byte>(conversion.values[alpha * 256 + source[i + channel]]);
            destination[i + 3] = static_cast<byte>(alpha);
        }
        output.advance_mut_unchecked(pixels.len());
    }
    return Ok(Level { level.width, level.height, output.freeze() });
}

} // namespace vui::image_upload
