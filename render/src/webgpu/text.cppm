module;
#include <rstd/macro.hpp>
module vui.render:webgpu.text;
import vui;
import vectext;
import wasmto;
import licolor;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;
using wasmto::JsError;
using wasmto::JsValue;

namespace vui::gpu {
struct TextRaster {
    ImageData image;
    Rect bounds;
};

class TextRasterizer {
    struct Entry {
        Serial id;
        Color color;
        TextColors colors;
        TextEffects effects;
        Scalar scale;
        TextRaster raster;
    };
    Option<vectext::TextCanvas> canvas_;
    Vec<Entry> cache_;
    Serial bytes_ {};

    static auto paint(Color color, Scalar stroke = 0) -> vectext::CanvasPaint {
        const auto straight = licolor::unpremultiply(licolor::Premultiplied<licolor::SrgbPrimaries> {
            { f64(color.r), f64(color.g), f64(color.b) },
            f64(color.a) });
        const auto pixel = licolor::encode_srgba8({ licolor::to_encoded(straight.color), straight.alpha });
        return { { pixel.r.to_primitive(), pixel.g.to_primitive(), pixel.b.to_primitive() }, color.a, stroke };
    }
    static auto error() -> JsError {
        return JsError(JsValue::error("Could not rasterize browser text"_str));
    }

  public:
    auto rasterize(const TextLayout &layout, Color color, const TextColors &colors,
                   const TextEffects &effects, Scalar scale, usize &hint) -> Result<Option<TextRaster>, JsError> {
        const auto ink = layout.ink_bounds();
        if (ink.width <= 0 || ink.height <= 0)
            return Ok(None());
        if (!finite(scale) || scale <= 0 || !effects.valid())
            return Err(error());
        // Match the native transformed-glyph scale buckets. Positions stay in logical units.
        scale = __builtin_ceil(scale * 8) / 8;
        const auto matches = [&](const Entry &item) {
            return item.id == layout.id() && item.color == color && item.colors == colors &&
                   item.effects == effects && item.scale == scale;
        };
        if (hint < cache_.len() && matches(cache_[hint]))
            return Ok(Some(TextRaster(cache_[hint].raster)));
        for (usize i {}; i < cache_.len(); ++i)
            if (matches(cache_[i])) {
                hint = i;
                return Ok(Some(TextRaster(cache_[i].raster)));
            }
        const auto dx = effects.shadow_color.a > 0 ? effects.shadow_offset.x : 0.;
        const auto dy = effects.shadow_color.a > 0 ? effects.shadow_offset.y : 0.;
        const auto pad = effects.outline_width + 2 / scale;
        const auto x = __builtin_floor((ink.x - pad + rstd::cmp::min(0., dx)) * scale);
        const auto y = __builtin_floor((ink.y - pad + rstd::cmp::min(0., dy)) * scale);
        const auto w = __builtin_ceil((ink.x + ink.width + pad + rstd::cmp::max(0., dx)) * scale) - x;
        const auto h = __builtin_ceil((ink.y + ink.height + pad + rstd::cmp::max(0., dy)) * scale) - y;
        if (!finite(w) || !finite(h) || w <= 0 || h <= 0 || w > image_max_extent || h > image_max_extent || w * h > image_max_pixels)
            return Err(error());
        const auto width = Index(w), height = Index(h);
        if (!canvas_)
            canvas_ = Some(rstd_try(vectext::TextCanvas::create(), Err(error())));
        rstd_try(canvas_->begin(width, height, scale), Err(error()));
        auto draw = [&](Color base, Scalar stroke, Point offset, bool rich) -> Result<empty, JsError> {
            auto current = base;
            auto style = paint(base, stroke);
            for (const auto &glyph : layout.glyphs()) {
                if (!glyph.drawable)
                    continue;
                auto symbol = layout.fonts()[usize(glyph.font)].canvas_glyph(glyph.glyph);
                if (!symbol)
                    return Err(error());
                if (rich) {
                    auto next = colors.color(glyph.byte_start, base);
                    if (next != current) {
                        current = next;
                        style = paint(next, stroke);
                    }
                }
                rstd_try(canvas_->draw(*symbol, { glyph.position.x + offset.x - x / scale, glyph.position.y + offset.y - y / scale }, style), Err(error()));
            }
            return Ok(empty {});
        };
        if (effects.shadow_color.a > 0) {
            if (effects.outline_width > 0)
                rstd_try(draw(effects.shadow_color, effects.outline_width, effects.shadow_offset, false));
            rstd_try(draw(effects.shadow_color, 0, effects.shadow_offset, false));
        }
        if (effects.outline_width > 0 && effects.outline_color.a > 0)
            rstd_try(draw(effects.outline_color, effects.outline_width, {}, false));
        rstd_try(draw(color, 0, {}, true));
        auto pixels = rstd_try(canvas_->pixels(width, height), Err(error()));
        auto rgba = rstd::bytes::Bytes::from_vec(rstd::move(pixels));
        auto image = rstd_try(ImageData::rgba8_srgb_owned(width, height, rstd::move(rgba), scale), Err(error()));
        TextRaster raster { rstd::move(image), { x / scale, y / scale, w / scale, h / scale } };
        constexpr Serial budget = 16 * 1024 * 1024;
        if (raster.image.byte_size() <= budget) {
            while (!cache_.is_empty() && (cache_.len() >= usize(512) || bytes_ + raster.image.byte_size() > budget))
                bytes_ -= cache_.remove(usize()).raster.image.byte_size();
            bytes_ += raster.image.byte_size();
            hint = cache_.len();
            cache_.push({ layout.id(), color, colors, effects, scale, raster });
        }
        return Ok(Some(rstd::move(raster)));
    }
};
} // namespace vui::gpu
