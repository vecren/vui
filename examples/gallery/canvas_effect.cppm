export module vui.examples.gallery:canvas_effect;
#if !LITO_FEAT_WEBGPU
import :canvas_effect_shader;
#endif
import vui.render.effect;
import :style;
import vui.compose;
import rstd;

namespace examples::gallery::detail {
namespace {
constexpr Index mirror_params_bytes = 16;
constexpr Index panel_width = 192, panel_height = 128;
constexpr Index texture_x = 16, backdrop_x = 224;
constexpr Scalar preview_width = 432;
constexpr Rect image_rect{0, 0, panel_width, panel_height};
constexpr Rect source_rect{20, 16, 152, 96};

struct Rgb {
    unsigned char r, g, b;

    auto color() const -> Color { return Color::from_srgba8(r, g, b).unwrap(); }
};

constexpr Rgb tiles[2][4]{
    {{234, 105, 80}, {245, 180, 84}, {54, 169, 157}, {62, 94, 178}},
    {{196, 58, 102}, {217, 123, 155}, {47, 123, 105}, {97, 128, 194}},
};
constexpr Rgb marker{248, 231, 151};

auto make_image() -> ImageData {
    Vec<unsigned char> rgba;
    rgba.reserve(usize(panel_width * panel_height * 4));
    for (Index y{}; y < panel_height; ++y) {
        for (Index x{}; x < panel_width; ++x) {
            const auto pixel = tiles[y / 64][x / 48];
            rgba.push(static_cast<unsigned char>(pixel.r));
            rgba.push(static_cast<unsigned char>(pixel.g));
            rgba.push(static_cast<unsigned char>(pixel.b));
            rgba.push(255);
        }
    }
    return ImageData::rgba8_srgb(panel_width, panel_height, rgba.as_slice()).unwrap();
}

auto mirror_params(const EffectProgram &program, float intensity) -> EffectParams {
    const float values[]{intensity, 0, 0, 0};
    static_assert(sizeof(values) == mirror_params_bytes);
    const auto bytes = slice<u8>::from_raw_parts(reinterpret_cast<const rstd::byte *>(values), usize(sizeof(values)));
    return effect_params(program, rstd::bytes::Bytes::copy_from_slice(bytes)).unwrap();
}

struct EffectDemo {
    EffectProgram program;
    EffectParams params;
    ImageData image;

    void draw(Canvas &canvas, Size size) const {
        const auto scale = rstd::min(Scalar(1), rstd::min(size.width / preview_width, size.height / panel_height));
        if (scale <= 0)
            return;
        const auto lens = Shape::rounded_rect(source_rect, 16);
        canvas.save();
        canvas.transform({scale, 0, 0, scale, (size.width - scale * preview_width) / 2, 0});
        canvas.save();
        canvas.transform({1, 0, 0, 1, texture_x, 0});
        canvas.image(image, image_rect, image_rect);
        canvas.save();
        canvas.clip(lens);
        const auto input = EffectTexture::image(image, Some(Rect(source_rect)));
        canvas.texture_effect(source_rect, program, params, slice<EffectTexture>::from_raw_parts(&input, usize(1)));
        canvas.restore();
        canvas.restore();

        canvas.save();
        canvas.transform({1, 0, 0, 1, backdrop_x, 0});
        for (Index y{}; y < 2; ++y)
            for (Index x{}; x < 4; ++x)
                canvas.rect({Scalar(x * 48), Scalar(y * 64), 48, 64}, tiles[y][x].color());
        canvas.backdrop_effect(lens, program, params, {});
        canvas.fill(Shape::ellipse({88, 56, 16, 16}), marker.color());
        canvas.restore();
        canvas.restore();
    }
};

auto make_demo() -> Result<EffectDemo, EffectError> {
    constexpr EffectLayout layout{.abi_version = 1, .sampler_count = 1, .params_bytes = mirror_params_bytes};
#if LITO_FEAT_WEBGPU
    constexpr auto shader = R"wgsl(
fn mirror(uv: vec2f) -> vec4f {
    let src = vui_sample_0(uv);
    let reflected = vui_sample_0(vec2f(1.0 - uv.x, uv.y));
    return mix(src, reflected.bgra, vui_params[0].x);
}
)wgsl"_str;
    auto loaded = load_wgsl_effect({.source = shader, .entry_point = "mirror"_str, .layout = layout});
#else
    const auto words =
        slice<Index>::from_raw_parts(mirror_spirv.words, usize(sizeof(mirror_spirv.words) / sizeof(Index)));
    auto loaded =
        load_spirv_effect({.words = words,
                           .entry_point = "main"_str,
                           .layout = layout,
                           .debug_name = "example mirror"_str});
#endif
    if (loaded.is_err())
        return Err(loaded.unwrap_err());
    auto program = loaded.unwrap();
    auto params = mirror_params(program, 1);
    return Ok(EffectDemo{rstd::move(program), rstd::move(params), make_image()});
}

struct EffectPainter {
    using Node = EffectPainter;
    static constexpr bool auto_invalidate = false;

    auto create() const -> cx::ComposeResult<Node> { return Ok(Node {}); }
    auto update(Node &, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        return Ok(empty {});
    }
    auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
        static const auto demo = make_demo();
        if (demo.is_err())
            return Err(UiError::PaintFailed);
        auto &paint = context.paint();
        demo->draw(paint.canvas(), paint.size());
        return Ok(empty{});
    }
};
} // namespace

auto effect_canvas(Scalar width) -> cx::Element {
    const auto extent = rstd::cmp::max(Scalar(0), rstd::min(preview_width, width));
    auto caption = [extent](ref<str> text) {
        return cx::Stack{label(text, 14, muted).style(label_style().horizontal(Alignment::Center).build())}.style(
            NodeStyleBuilder{}.width(extent / 2).build());
    };
    auto artwork = cx::native(LayoutKind::Leaf)
                       .style(NodeStyleBuilder{}
                                  .width(extent)
                                  .height(extent / preview_width * panel_height)
                                  .hit_test_visible(false)
                                  .build())
                       .behavior(EffectPainter{});
    auto preview = cx::Column{cx::Row{caption("Texture"_str), caption("Backdrop"_str)}, rstd::move(artwork)}
                       .style(NodeStyleBuilder{}.width(extent).horizontal(Alignment::Center).build())
                       .gap(8);
    return cx::Stack{rstd::move(preview)}.style(fill().hit_self(false).build());
}
} // namespace examples::gallery::detail
