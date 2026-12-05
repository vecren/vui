export module vui.examples.gallery:glass;
import :parts;
import vui.compose;
import vui.image;
import rstd;

namespace examples::gallery::detail {
enum class GlassTexture { Backdrop,
                          Light,
                          Frost,
                          Sheen };

struct GlassTextureProvider {
    GlassTexture texture;
    auto obtain_key(const ImageConfiguration &) const -> Result<ImageKey, ImageReadError>;
    auto load(const ImageKey &key) const -> Result<ImageData, ImageReadError>;
};
} // namespace examples::gallery::detail

namespace rstd {
using examples::gallery::detail::GlassTextureProvider;

template <>
struct Impl<vui::ImageProvider, GlassTextureProvider> : ImplBase<GlassTextureProvider> {
    auto obtain_key(const vui::ImageConfiguration &configuration) const -> Result<vui::ImageKey, vui::ImageReadError> {
        return self().obtain_key(configuration);
    }
    auto load(const vui::ImageKey &key) const -> Result<vui::ImageData, vui::ImageReadError> {
        return self().load(key);
    }
};
} // namespace rstd

namespace examples::gallery::detail {
using namespace rstd::literals;

namespace {
struct Pixel { Scalar red, green, blue, alpha{255}; };

auto unit(Scalar value) -> Scalar { return rstd::cmp::max(Scalar(0), rstd::min(Scalar(1), value)); }

auto grain(Index x, Index y) -> Scalar {
    auto bits = (x * 0x1f123bb5u) ^ (y * 0x5f356495u);
    bits = (bits ^ (bits >> 16)) * 0x45d9f3bu;
    return Scalar((bits ^ (bits >> 16)) & 255) / 255 - .5;
}

auto light(Scalar x, Scalar y, Scalar u, Scalar v) -> Scalar {
    const auto dx = (x - u) / .58;
    const auto dy = (y - v) / .68;
    return __builtin_exp(-(dx * dx + dy * dy) * 2.6);
}

auto texture(Index width, Index height, auto sample) -> ImageData {
    Vec<unsigned char> pixels;
    pixels.reserve(usize(width) * usize(height) * usize(4));
    auto byte = [](Scalar value) { return static_cast<unsigned char>(255 * unit(value / 255) + .5); };
    for (Index y{}; y < height; ++y) {
        for (Index x{}; x < width; ++x) {
            auto color = sample((x + .5) / width, (y + .5) / height, grain(x, y));
            pixels.push(byte(color.red));
            pixels.push(byte(color.green));
            pixels.push(byte(color.blue));
            pixels.push(byte(color.alpha));
        }
    }
    return ImageData::rgba8_srgb(width, height, pixels.as_slice()).unwrap();
}

auto backdrop_image() -> ImageData {
    return texture(384, 320, [](Scalar x, Scalar y, Scalar noise) {
        const auto halo = light(x, y, .48, .32);
        const auto cool = light(x, y, -.12, .20);
        const auto gray = 10 + 15 * halo + 2 * noise;
        return Pixel{gray, gray + 11 * cool, gray + 18 * cool};
    });
}

auto panel_light() -> ImageData {
    return texture(160, 112, [](Scalar x, Scalar y, Scalar noise) {
        const auto fade = unit(9 * rstd::min(x, 1 - x)) * unit(9 * rstd::min(y, 1 - y));
        const auto gray = 128 * __builtin_sqrt(light(x, y, .44, .39) * fade) + 2 * noise;
        return Pixel{gray, gray, gray, 18};
    });
}

auto frost_image() -> ImageData {
    return texture(256, 160, [](Scalar, Scalar, Scalar noise) {
        const auto gray = 228 + 14 * noise;
        return Pixel{gray, gray, gray, 3.25};
    });
}

auto sheen_image() -> ImageData {
    return texture(96, 32, [](Scalar x, Scalar y, Scalar noise) {
        const auto sheen = __builtin_exp(-6 * y) * (1 - .55 * x);
        const auto gray = 126 * __builtin_sqrt(sheen) + noise;
        return Pixel{gray, gray, gray, 24};
    });
}

auto glass_loader() -> ImageLoader & {
    static ImageLoader loader;
    return loader;
}

auto glass_image(GlassTexture texture) -> ImageRegion {
    return ImageRegion::whole(glass_loader().resolve(GlassTextureProvider { texture }).unwrap());
}
} // namespace

auto GlassTextureProvider::obtain_key(const ImageConfiguration &) const -> Result<ImageKey, ImageReadError> {
    return Ok(ImageKey::make<GlassTextureProvider>("glass"_Str, { Serial(texture) }));
}

auto GlassTextureProvider::load(const ImageKey &key) const -> Result<ImageData, ImageReadError> {
    switch (GlassTexture(key.variants()[usize()])) {
    case GlassTexture::Backdrop:
        return Ok(backdrop_image());
    case GlassTexture::Light:
        return Ok(panel_light());
    case GlassTexture::Frost:
        return Ok(frost_image());
    case GlassTexture::Sheen:
        return Ok(sheen_image());
    }
    return Err(ImageReadError { ImageReadStage::InvalidInput });
}

auto glass_image_stats() -> ImageLoaderStats {
    return glass_loader().stats();
}

constexpr auto white(float opacity) -> Color { return {opacity, opacity, opacity, opacity}; }

void glass_sheen(Canvas &canvas, Shape shape) {
    if (shape.empty()) return;
    const auto image = glass_image(GlassTexture::Sheen);
    canvas.save();
    canvas.clip(shape);
    canvas.image(image.image, shape.bounds, image.source);
    canvas.restore();
}

struct GlassPaint {
    float opacity{1};
    Scalar blur{};
    Color tint{0, 0, 0, 0};

    auto paint(PaintContext &context) -> Result<empty, UiError> {
        auto &canvas = context.canvas();
        const auto size = context.size();
        const auto shape = Shape::rounded_rect({0, 0, size.width, size.height}, context.style().radius);
        if (!shape.empty()) {
            if (blur > 0) canvas.backdrop_blur(shape, blur);
            if (tint.a > 0) canvas.fill(shape, tint);
            canvas.save();
            canvas.clip(shape);
            const auto glow = glass_image(GlassTexture::Light);
            canvas.image(glow.image, shape.bounds, glow.source);
            const auto image = glass_image(GlassTexture::Frost);
            canvas.image(image.image, shape.bounds, image.source, ImageSampling::Linear, white(opacity));
            canvas.restore();
        }
        context.children();
        canvas.border(shape, 1, white(.012f));
        return Ok(empty{});
    }
};

struct BackdropPaint {
    auto paint(PaintContext &context) -> Result<empty, UiError> {
        const auto size = context.size();
        if (size.width > 0 && size.height > 0) {
            const auto image = glass_image(GlassTexture::Backdrop);
            context.canvas().image(image.image, {0, 0, size.width, size.height}, image.source);
        }
        context.children();
        return Ok(empty{});
    }
};

auto glass(LayoutKind layout, Vec<cx::Element> children, GlassPaint material = {}) -> cx::Element {
    auto mount = [material](UiSession &session, UiId id) { return session.document().install_paint(id, material); };
    return cx::element(MountedPart{layout, mount}, rstd::move(children));
}
} // namespace examples::gallery::detail
