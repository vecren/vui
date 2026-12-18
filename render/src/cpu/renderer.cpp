module vui.render;
import :common.scene;
import vui;
import rstd;

using namespace rstd::prelude;

namespace vui::canvas {
namespace {
constexpr Color clear { 0, 0, 0, 0 };

struct XY {
    float x, y;
};

auto clamp(float v, float lo = 0, float hi = 1) -> float { return v < lo ? lo : v > hi ? hi : v; }
auto square(float x) -> float { return x * x; }
auto axis_hits(Index pixel, float scale, float offset, float start, float length) -> int {
    const float end = start + length;
    int count {};
    for (int i = 0; i < 4; ++i) {
        const float v = scale * (float(pixel) + .125f + i * .25f) + offset;
        count += v >= start && v < end;
    }
    return count;
}
auto mix(Color a, Color b, float t) -> Color {
    return { a.r * (1 - t) + b.r * t, a.g * (1 - t) + b.g * t, a.b * (1 - t) + b.b * t,
             a.a * (1 - t) + b.a * t };
}
auto over(Color src, Color dst) -> Color {
    const auto rest = dst.opacity(1 - src.a);
    return { src.r + rest.r, src.g + rest.g, src.b + rest.b, src.a + rest.a };
}
auto linear(float v) -> float {
    return v <= .04045f ? v / 12.92f : __builtin_powf((v + .055f) / 1.055f, 2.4f);
}
auto srgb(float v) -> float {
    return v <= .0031308f ? v * 12.92f : 1.055f * __builtin_powf(v, 1.f / 2.4f) - .055f;
}
auto premultiply(Color c, bool encoded) -> Color {
    if (encoded)
        c = { linear(c.r), linear(c.g), linear(c.b), c.a };
    return { c.r * c.a, c.g * c.a, c.b * c.a, c.a };
}
auto straight(Color c, bool encoded) -> Color {
    if (c.a <= 0)
        return clear;
    const auto r = clamp(c.r / c.a), g = clamp(c.g / c.a), b = clamp(c.b / c.a);
    return encoded ? Color { srgb(r), srgb(g), srgb(b), c.a } : Color { r, g, b, c.a };
}
auto mask_alpha(Color color, Index mode, bool encoded) -> float {
    if (mode == 1)
        return color.a;
    const auto c = straight(color, encoded);
    return (c.r * .2125f + c.g * .7154f + c.b * .0721f) * c.a;
}

auto radial_parameter(XY p, XY d, float r0, float dr, float &t) -> bool {
    if ((d.x == 0 && d.y == 0 && dr == 0) || (r0 == 0 && dr == 0))
        return false;
    const float a = square(d.x) + square(d.y) - square(dr);
    const float b = -(p.x * d.x + p.y * d.y) - r0 * dr;
    const float c = square(p.x) + square(p.y) - square(r0);
    if (a == 0) {
        if (b == 0)
            return false;
        t = -c / (2 * b);
        return __builtin_fmaf(t, dr, r0) >= 0;
    }
    const float discriminant = __builtin_fmaf(-a, c, b * b);
    if (discriminant < 0)
        return false;
    const float root = __builtin_sqrtf(discriminant);
    const float q = -b - (b >= 0 ? root : -root);
    const float left = q / a, right = q == 0 ? left : c / q;
    t = rstd::cmp::max(left, right);
    if (__builtin_fmaf(t, dr, r0) >= 0)
        return true;
    t = rstd::cmp::min(left, right);
    return __builtin_fmaf(t, dr, r0) >= 0;
}

struct Raster {
    const Index *words;

    auto f(Index i) const -> float { return rstd::bit_cast<float>(words[i]); }
    auto color(Index i) const -> Color { return { f(i), f(i + 1), f(i + 2), f(i + 3) }; }
    auto map(Index m, XY p) const -> XY {
        return { f(m) * p.x + f(m + 1) * p.y + f(m + 2), f(m + 3) * p.x + f(m + 4) * p.y + f(m + 5) };
    }

    auto gradient(Index g, XY center) const -> Color {
        const auto p = map(g + 1, center);
        const XY d { f(g + 7), f(g + 8) };
        const auto spread = words[g + 11];
        const auto encoded = words[g + 12] != 0;
        const auto count = words[g + 13], start = g + 14;
        float t;
        if (words[g] == 1) {
            const float length2 = square(d.x) + square(d.y);
            if (length2 == 0)
                return premultiply(color(start + (count - 1) * 5 + 1), encoded);
            t = (p.x * d.x + p.y * d.y) / length2;
        } else if (!radial_parameter(p, d, f(g + 9), f(g + 10), t)) {
            return clear;
        }
        if (__builtin_isnan(t) || (spread && __builtin_isinf(t)))
            return clear;
        if (spread == 1)
            t -= __builtin_floorf(t);
        else if (spread == 2)
            t = 1 - __builtin_fabsf(t - 2 * __builtin_floorf(t * .5f) - 1);
        t = clamp(t);
        Index lo = 0, hi = count;
        while (lo < hi) {
            const auto mid = (lo + hi) / 2;
            if (f(start + mid * 5) <= t)
                lo = mid + 1;
            else
                hi = mid;
        }
        if (!lo)
            return premultiply(color(start + 1), encoded);
        const auto before = start + (lo - 1) * 5;
        auto value = color(before + 1);
        if (lo < count)
            value = mix(value, color(before + 6), (t - f(before)) / (f(before + 5) - f(before)));
        return premultiply(value, encoded);
    }

    auto image(Index cmd, XY center) const -> Color {
        auto uv = map(cmd + 8, center);
        if (!__builtin_isfinite(uv.x) || !__builtin_isfinite(uv.y))
            return clear;
        const auto width = words[cmd + 14], height = words[cmd + 15];
        const auto pixels = words[cmd + 16], format = words[cmd + 18];
        const float x = f(cmd + 19), y = f(cmd + 20);
        const auto left = rstd::cmp::max(__builtin_floorf(x), 0.f), top = rstd::cmp::max(__builtin_floorf(y), 0.f);
        const auto right = rstd::cmp::min(__builtin_ceilf(x + f(cmd + 21)), float(width)) - 1;
        const auto bottom = rstd::cmp::min(__builtin_ceilf(y + f(cmd + 22)), float(height)) - 1;
        uv.x = clamp(uv.x, left, right + 1);
        uv.y = clamp(uv.y, top, bottom + 1);
        auto sample = [&](float u, float v) {
            const auto ix = rstd::cmp::min(Index(clamp(u, left, right)), width - 1);
            const auto iy = rstd::cmp::min(Index(clamp(v, top, bottom)), height - 1);
            const auto word = words[pixels + iy * width + ix];
            const auto a = float(word >> 24) / 255.f;
            if (format == 1)
                return Color { a, a, a, a };
            const Color value { float(word & 255) / 255.f, float((word >> 8) & 255) / 255.f,
                                float((word >> 16) & 255) / 255.f, a };
            return format == 2 ? value : premultiply(value, true);
        };
        if (!words[cmd + 17])
            return sample(__builtin_floorf(uv.x), __builtin_floorf(uv.y));
        uv.x -= .5f;
        uv.y -= .5f;
        const float u = __builtin_floorf(uv.x), v = __builtin_floorf(uv.y);
        return mix(mix(sample(u, v), sample(u + 1, v), uv.x - u),
                   mix(sample(u, v + 1), sample(u + 1, v + 1), uv.x - u), uv.y - v);
    }

    auto path(Index g, Index x, Index y) const -> float {
        const auto top = words[g + 2];
        if (y < top || y >= words[g + 3])
            return 0;
        const auto row = words[g + 4] + 2 * (y - top);
        const auto first = words[row], count = words[row + 1];
        const bool parity = words[g + 1];
        int covered {};
        for (int j = 0; j < 4; ++j) {
            const float sy = float(y) + .125f + j * .25f;
            int winding[4] {};
            for (Index i = 0; i < count; ++i) {
                const auto edge = words[first + i];
                const auto y0 = f(edge + 1), y1 = f(edge + 3);
                if ((y0 > sy) == (y1 > sy))
                    continue;
                const auto x0 = f(edge), x1 = f(edge + 2);
                const float edge_x = (sy - y0) * (x1 - x0);
                for (int k = 0; k < 4; ++k) {
                    const float ray_x = (float(x) + .125f + k * .25f - x0) * (y1 - y0);
                    if (y1 > y0 ? ray_x < edge_x : ray_x > edge_x)
                        winding[k] += y1 > y0 ? 1 : -1;
                }
            }
            for (const auto w : winding)
                covered += parity ? (w & 1) : int(w != 0);
        }
        return float(covered) / 16;
    }

    auto radius(Index g, XY delta) const -> float {
        if (words[g] != 2)
            return 0;
        if (delta.y < 0)
            return f(g + (delta.x < 0 ? 11 : 12));
        return f(g + (delta.x < 0 ? 14 : 13));
    }

    auto inside(Index g, XY p, float inset) const -> bool {
        const float x = f(g + 7) + inset, y = f(g + 8) + inset;
        const float w = f(g + 9) - inset * 2, h = f(g + 10) - inset * 2;
        if (p.x < x || p.y < y || p.x >= x + w || p.y >= y + h)
            return false;
        if (words[g] == 1)
            return true;
        const XY delta { p.x - x - w * .5f, p.y - y - h * .5f };
        if (words[g] == 3)
            return square(delta.x / (w * .5f)) + square(delta.y / (h * .5f)) <= 1;
        const float r = rstd::cmp::max(0.f, radius(g, delta) - inset);
        const float dx = rstd::cmp::max(__builtin_fabsf(delta.x) - (w * .5f - r), 0.f);
        const float dy = rstd::cmp::max(__builtin_fabsf(delta.y) - (h * .5f - r), 0.f);
        return dx * dx + dy * dy <= r * r;
    }

    auto coverage(Index g, Index x, Index y) const -> float {
        if (!g)
            return 1;
        if (words[g] == 4)
            return path(g, x, y);
        const auto width = f(g + 15);
        if (words[g] == 1 && width == 0 && f(g + 2) == 0 && f(g + 4) == 0) {
            const auto columns = axis_hits(x, f(g + 1), f(g + 3), f(g + 7), f(g + 9));
            const auto rows = axis_hits(y, f(g + 5), f(g + 6), f(g + 8), f(g + 10));
            return float(columns * rows) / 16;
        }
        int hits {};
        for (int j = 0; j < 4; ++j) {
            for (int i = 0; i < 4; ++i) {
                const auto p = map(g + 1, { float(x) + .125f + i * .25f, float(y) + .125f + j * .25f });
                hits += inside(g, p, 0) && (width <= 0 || !inside(g, p, width));
            }
        }
        return float(hits) / 16;
    }

    auto clip(Index link, Index x, Index y) const -> float {
        float alpha = 1;
        while (link && alpha > 0) {
            alpha *= coverage(words[link + 1], x, y);
            link = words[link];
        }
        return alpha;
    }

    auto blur(Index g, XY center, float sigma) const -> float {
        const auto p = map(g + 1, center);
        const XY half { f(g + 9) * .5f, f(g + 10) * .5f };
        const XY delta { p.x - f(g + 7) - half.x, p.y - f(g + 8) - half.y };
        float distance;
        if (words[g] == 3) {
            const float rx = rstd::cmp::max(half.x, 1e-6f), ry = rstd::cmp::max(half.y, 1e-6f);
            const XY unit { delta.x / rx, delta.y / ry };
            const float length = __builtin_sqrtf(square(unit.x) + square(unit.y));
            const float grad = __builtin_sqrtf(square(unit.x / rx) + square(unit.y / ry));
            distance = grad > 0 ? length * (length - 1) / grad : -rstd::cmp::min(rx, ry);
            const float edge = rstd::cmp::max(__builtin_fabsf(delta.x) - half.x, __builtin_fabsf(delta.y) - half.y);
            distance = rstd::cmp::max(distance, edge);
        } else {
            const auto r = radius(g, delta);
            const float dx = __builtin_fabsf(delta.x) - (half.x - r), dy = __builtin_fabsf(delta.y) - (half.y - r);
            const float outside = __builtin_sqrtf(square(rstd::cmp::max(dx, 0.f)) + square(rstd::cmp::max(dy, 0.f)));
            distance = outside + rstd::cmp::min(rstd::cmp::max(dx, dy), 0.f) - r;
        }
        const float x = clamp(distance / sigma, -3, 3);
        const float tail = 1 / (1 + __builtin_expf(1.5957691f * (x + .044715f * x * x * x)));
        return clamp((tail - .001213f) / .997574f);
    }

    auto pixel(Index first, Index count, Index x, Index y) const -> Color {
        const XY center { float(x) + .5f, float(y) + .5f };
        Color backdrop[max_depth], content[max_depth];
        Index depth {};
        auto result = clear;
        for (Index i = 0; i < count; ++i) {
            const auto cmd = words[first + i], op = words[cmd];
            if (op == 4) {
                backdrop[depth++] = result;
                result = clear;
                continue;
            }
            if (op == 5) {
                content[depth - 1] = result;
                result = clear;
                continue;
            }
            if (op == 6) {
                --depth;
                if (const auto mask = words[cmd + 8])
                    result = content[depth].opacity(mask_alpha(result, mask, words[cmd + 10]));
                result = over(result.opacity(f(cmd + 7)).opacity(clip(words[cmd + 1], x, y)), backdrop[depth]);
                continue;
            }
            const auto g = words[cmd + 2];
            float alpha = op == 2 && f(cmd + 8) > 0 ? blur(g, center, f(cmd + 8)) : coverage(g, x, y);
            if (alpha == 0)
                continue;
            if (op == 2 && words[cmd + 9])
                alpha *= 1 - coverage(words[cmd + 9], x, y);
            alpha *= clip(words[cmd + 1], x, y);
            if (alpha == 0)
                continue;
            auto source = color(cmd + 4);
            if (op == 3)
                source = source.modulate(image(cmd, center));
            if (words[cmd + 3])
                source = source.modulate(gradient(words[cmd + 3], center));
            result = over(source.opacity(alpha), result);
        }
        return result;
    }
};
}

auto render_cpu(const Scene &scene) -> Result<Pixels, Error> {
    if (scene.words().is_empty())
        return Err(Error { ErrorKind::Invalid });
    const auto size = scene.size();
    const Raster raster { scene.words().as_raw_ptr() };
    Pixels output { size.width, size.height };
    output.rgba.resize(usize(size.width) * usize(size.height) * usize(4), 0);
    const auto cols = raster.words[2], table = raster.words[3];
    auto byte = [](float component) {
        return static_cast<unsigned char>(__builtin_isfinite(component) ? clamp(component) * 255 + .5f : 0.f);
    };
    for (Index y = 0; y < size.height; ++y) {
        auto *row = output.rgba.data() + Serial(y) * size.width * 4;
        for (Index col = 0; col < cols; ++col) {
            const auto tile = table + 2 * ((y / tile_size) * cols + col);
            const auto first = raster.words[tile], count = raster.words[tile + 1];
            if (!count)
                continue;
            const auto end = rstd::cmp::min(size.width, (col + 1) * tile_size);
            for (Index x = col * tile_size; x < end; ++x) {
                const auto c = straight(raster.pixel(first, count, x, y), true);
                auto *dst = row + x * 4;
                dst[0] = byte(c.r);
                dst[1] = byte(c.g);
                dst[2] = byte(c.b);
                dst[3] = byte(c.a);
            }
        }
    }
    return Ok(rstd::move(output));
}
}
