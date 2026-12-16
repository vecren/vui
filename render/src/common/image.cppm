module vui.render:common.image;
import vui;
import rstd;

using namespace rstd::prelude;

namespace vui::gpu::detail {
struct TextureUv {
    Scalar u, v, du, dv;
};

struct TextureMapping {
    Index width {}, height {};
    ContentAlpha alpha { ContentAlpha::Premultiplied };
    bool flip_y {}, decode_srgb {};

    static auto from(const TextureFrameInfo &info) -> TextureMapping {
        const bool hardware_srgb = info.format == ContentFormat::Rgba8Srgb || info.format == ContentFormat::Bgra8Srgb;
        return { info.width, info.height, info.alpha, info.origin == ContentOrigin::BottomLeft, info.color_space == ContentColorSpace::Srgb && !hardware_srgb };
    }
    auto normalized(Point pixel) const -> Point {
        const auto v = pixel.y / height;
        return { pixel.x / width, flip_y ? 1 - v : v };
    }
    auto uv(Rect source) const -> TextureUv {
        const auto origin = normalized({ source.x, source.y });
        const auto dv = source.height / height;
        return { origin.x, origin.y, source.width / width, flip_y ? -dv : dv };
    }
    auto shader_alpha() const -> Index {
        return alpha == ContentAlpha::Straight ? 1 : alpha == ContentAlpha::Opaque ? 2
                                                                                   : 0;
    }
    auto needs_manual_linear(ImageSampling sampling) const -> bool {
        return sampling == ImageSampling::Linear && (decode_srgb || alpha == ContentAlpha::Straight);
    }
};

void record_resident(auto &tickets, auto &results, ImageResidentResult result) {
    if (!result.ticket)
        return;
    if (auto found = tickets.get(result.ticket)) {
        auto &previous = results[usize(**found)];
        previous.bound &= result.bound && previous.image_id == result.image_id;
    } else {
        tickets.insert(result.ticket, Index(results.len().to_primitive()));
        results.push(rstd::move(result));
    }
}
} // namespace vui::gpu::detail
