module vui.render;
import :common.scene;
import vui;
import rstd;

using namespace rstd::prelude;

namespace vui::canvas {
namespace {
auto decoded_channel() -> slice<f32> {
    static const auto table = [] {
        rstd::array<f32, 256> result {};
        for (Index i {}; i < 256; ++i) {
            const auto v = float(i) / 255;
            result[usize(i)] = f32(v <= .04045f ? v / 12.92f : __builtin_powf((v + .055f) / 1.055f, 2.4f));
        }
        return result;
    }();
    return table.as_slice();
}

template <Index N>
struct Raster {
    using V = rstd::simd::Simd<f32, N>;
    using I = rstd::simd::Simd<i32, N>;
    using U = rstd::simd::Simd<u32, N>;
    using Mask = rstd::simd::Mask<N>;
    using Packed = rstd::simd::Simd<u8, 4 * N>;

    struct XY {
        V x, y;
    };
    struct Span {
        V r, g, b, a;

        auto modulate(Span c) const -> Span { return { r * c.r, g * c.g, b * c.b, a * c.a }; }
        auto opacity(V t) const -> Span { return { r * t, g * t, b * t, a * t }; }
        auto operator==(const Span &) const -> bool = default;
    };

    const Index *words;

    static auto splat(float v) -> V { return V::splat(f32(v)); }
    static auto square(auto v) { return v * v; }
    static auto clamp(V v) -> V { return v.max(V {}).min(splat(1)); }
    static auto columns(Index x) -> V {
        V positions;
        for (Index i {}; i < N; ++i)
            positions = positions.with_lane(usize(i), f32(float(x + i)));
        return positions;
    }
    static auto select(Mask mask, Span a, Span b = {}) -> Span {
        return { mask.select(a.r, b.r), mask.select(a.g, b.g), mask.select(a.b, b.b), mask.select(a.a, b.a) };
    }
    static auto mix(Span a, Span b, V t) -> Span {
        const auto s = splat(1) - t;
        return { a.r * s + b.r * t, a.g * s + b.g * t, a.b * s + b.b * t, a.a * s + b.a * t };
    }
    static auto over(Span src, Span dst) -> Span {
        const auto rest = dst.opacity(splat(1) - src.a);
        return { src.r + rest.r, src.g + rest.g, src.b + rest.b, src.a + rest.a };
    }
    static auto srgb(V v) -> V {
        const auto low = v.simd_le(splat(.0031308f));
        if (low.all())
            return v * splat(12.92f);
        return low.select(v * splat(12.92f), splat(1.055f) * v.powf(f32(1.f / 2.4f)) - splat(.055f));
    }
    static auto premultiply(Span c, bool encoded) -> Span {
        if (encoded) {
            auto linear = [](V v) {
                return v.simd_le(splat(.04045f)).select(v / splat(12.92f), ((v + splat(.055f)) / splat(1.055f)).max(V {}).powf(f32(2.4f)));
            };
            c = { linear(c.r), linear(c.g), linear(c.b), c.a };
        }
        return { c.r * c.a, c.g * c.a, c.b * c.a, c.a };
    }
    static auto straight(Span c, bool encoded) -> Span {
        const auto visible = c.a.simd_gt(V {});
        const auto alpha = visible.select(c.a, splat(1));
        const auto r = clamp(c.r / alpha), g = clamp(c.g / alpha), b = clamp(c.b / alpha);
        return select(visible, encoded ? Span { srgb(r), srgb(g), srgb(b), c.a } : Span { r, g, b, c.a });
    }
    static auto mask_alpha(Span color, Index mode, bool encoded) -> V {
        if (mode == 1)
            return color.a;
        const auto c = straight(color, encoded);
        return (c.r * splat(.2125f) + c.g * splat(.7154f) + c.b * splat(.0721f)) * c.a;
    }

    auto f(Index i) const -> float { return rstd::bit_cast<float>(words[i]); }
    auto v(Index i) const -> V { return splat(f(i)); }
    auto color(Index i) const -> Span { return { v(i), v(i + 1), v(i + 2), v(i + 3) }; }
    auto map(Index m, XY p) const -> XY {
        return { v(m) * p.x + v(m + 1) * p.y + v(m + 2), v(m + 3) * p.x + v(m + 4) * p.y + v(m + 5) };
    }

    static auto radial_parameter(XY p, float dx, float dy, float r0, float dr, V &t) -> Mask {
        if ((dx == 0 && dy == 0 && dr == 0) || (r0 == 0 && dr == 0))
            return {};
        const float a = square(dx) + square(dy) - square(dr);
        const auto b = -(p.x * splat(dx) + p.y * splat(dy)) - splat(r0 * dr);
        const auto c = square(p.x) + square(p.y) - splat(square(r0));
        auto valid = [&](V value) {
            return value.mul_add(splat(dr), splat(r0)).simd_ge(V {});
        };
        if (a == 0) {
            const auto nonzero = b.simd_ne(V {});
            t = -c / nonzero.select(splat(2) * b, splat(1));
            return nonzero & valid(t);
        }
        const auto discriminant = splat(-a).mul_add(c, b * b);
        const auto root = discriminant.max(V {}).sqrt();
        const auto q = -b - b.simd_ge(V {}).select(root, -root);
        const auto left = q / splat(a);
        const auto zero = q.simd_eq(V {});
        const auto right = zero.select(left, c / zero.select(splat(1), q));
        const auto high = left.max(right);
        t = valid(high).select(high, left.min(right));
        return discriminant.simd_ge(V {}) & valid(t);
    }

    auto gradient(Index g, XY center) const -> Span {
        const auto p = map(g + 1, center);
        const auto dx = f(g + 7), dy = f(g + 8);
        const auto spread = words[g + 11];
        const auto encoded = words[g + 12] != 0;
        const auto count = words[g + 13], start = g + 14;
        V t;
        auto valid = Mask::splat(true);
        if (words[g] == 1) {
            const auto length2 = square(dx) + square(dy);
            if (length2 == 0)
                return premultiply(color(start + (count - 1) * 5 + 1), encoded);
            t = (p.x * splat(dx) + p.y * splat(dy)) / splat(length2);
        } else {
            valid = radial_parameter(p, dx, dy, f(g + 9), f(g + 10), t);
        }
        valid = valid & (spread ? t.is_finite() : ~t.is_nan());
        if (!valid.any())
            return {};
        t = valid.select(t, V {});
        if (spread == 1)
            t = t - t.floor();
        else if (spread == 2)
            t = splat(1) - (t - splat(2) * (t * splat(.5f)).floor() - splat(1)).abs();
        t = clamp(t);

        // One binary search per distinct stop interval spanned by the pixels.
        Span result;
        auto pending = valid;
        while (auto index = pending.first_set()) {
            const float x = t[*index].to_primitive();
            Index lo = 0, hi = count;
            while (lo < hi) {
                const auto mid = (lo + hi) / 2;
                if (f(start + mid * 5) <= x)
                    lo = mid + 1;
                else
                    hi = mid;
            }
            const auto after = start + lo * 5;
            auto active = pending;
            if (lo)
                active = active & t.simd_ge(v(after - 5));
            if (lo < count)
                active = active & t.simd_lt(v(after));
            auto value = color(lo ? after - 4 : start + 1);
            if (lo && lo < count)
                value = mix(value, color(after + 1), (t - v(after - 5)) / (v(after) - v(after - 5)));
            result = select(active, value, result);
            pending = pending & ~active;
        }
        return premultiply(result, encoded);
    }

    auto image(Index cmd, XY center) const -> Span {
        auto uv = map(cmd + 8, center);
        const auto valid = uv.x.is_finite() & uv.y.is_finite();
        const auto width = words[cmd + 14], height = words[cmd + 15];
        const auto pixels = words[cmd + 16], format = words[cmd + 18];
        const float x = f(cmd + 19), y = f(cmd + 20);
        const auto left = splat(rstd::cmp::max(__builtin_floorf(x), 0.f));
        const auto top = splat(rstd::cmp::max(__builtin_floorf(y), 0.f));
        const auto right = splat(rstd::cmp::min(__builtin_ceilf(x + f(cmd + 21)), float(width)) - 1);
        const auto bottom = splat(rstd::cmp::min(__builtin_ceilf(y + f(cmd + 22)), float(height)) - 1);
        uv.x = uv.x.max(left).min(right + splat(1));
        uv.y = uv.y.max(top).min(bottom + splat(1));
        auto sample = [&](V u, V v) {
            const auto ix = u.max(left).min(right).template cast<u32>().min(U::splat(u32(width - 1)));
            const auto iy = v.max(top).min(bottom).template cast<u32>().min(U::splat(u32(height - 1)));
            const auto texel = iy * U::splat(u32(width)) + ix;
            U rgba;
            for (Index i {}; i < N; ++i) {
                const auto index = pixels + texel[usize(i)].to_primitive();
                rgba = rgba.with_lane(usize(i), u32(words[index]));
            }
            const auto a = rgba.wrapping_shr(u64(24)).template cast<f32>() / splat(255);
            if (format == 1)
                return Span { a, a, a, a };
            auto channel = [&](Index n) {
                const auto byte = rgba.wrapping_shr(u64(n)) & U::splat(u32(255));
                return format == 2 ? byte.template cast<f32>() / splat(255)
                                   : V::gather_or_default(decoded_channel(), byte) * a;
            };
            return Span { channel(0), channel(8), channel(16), a };
        };
        if (!words[cmd + 17])
            return select(valid, sample(uv.x, uv.y));
        uv.x = uv.x - splat(.5f);
        uv.y = uv.y - splat(.5f);
        const auto u = uv.x.floor(), w = uv.y.floor();
        const auto top_row = mix(sample(u, w), sample(u + splat(1), w), uv.x - u);
        const auto bottom_row = mix(sample(u, w + splat(1)), sample(u + splat(1), w + splat(1)), uv.x - u);
        return select(valid, mix(top_row, bottom_row, uv.y - w));
    }

    auto path(Index g, Index x, Index y) const -> V {
#pragma clang fp contract(off)
        const auto top = words[g + 2];
        if (y < top || y >= words[g + 3])
            return {};
        const auto row = words[g + 4] + 2 * (y - top);
        const auto first = words[row], count = words[row + 1];
        const bool parity = words[g + 1];
        const auto left = float(x) + .125f, right = float(x + N) - .125f;
        const auto xs = columns(x) + splat(.125f);
        V covered;
        for (int j = 0; j < 4; ++j) {
            const float sy = float(y) + .125f + j * .25f;
            int winding {};
            I changes[4] {};
            bool crossing {};
            for (Index i = 0; i < count; ++i) {
                const auto edge = words[first + i];
                const auto y0 = f(edge + 1), y1 = f(edge + 3);
                if ((y0 > sy) == (y1 > sy))
                    continue;
                const auto x0 = f(edge), x1 = f(edge + 2);
                const float edge_x = (sy - y0) * (x1 - x0);
                const float dy = y1 - y0;
                const auto delta = dy > 0 ? 1 : -1;
                // Test the endpoints before evaluating individual subpixels. Keep
                // the cross products and half-open boundary shared with Compute.
                auto before = [&](float sx) {
                    const float ray_x = (sx - x0) * dy;
                    return dy > 0 ? ray_x < edge_x : ray_x > edge_x;
                };
                if (!before(left))
                    continue;
                if (before(right)) {
                    winding += delta;
                    continue;
                }
                crossing = true;
                for (int k = 0; k < 4; ++k) {
                    const auto ray_x = (xs + splat(k * .25f) - splat(x0)) * splat(dy);
                    const auto hit = dy > 0 ? ray_x.simd_lt(splat(edge_x)) : ray_x.simd_gt(splat(edge_x));
                    changes[k] = changes[k] + hit.select(I::splat(i32(delta)), I {});
                }
            }
            if (!crossing) {
                if (parity ? (winding & 1) : winding != 0)
                    covered = covered + splat(4);
            } else {
                for (const auto change : changes) {
                    auto w = I::splat(i32(winding)) + change;
                    if (parity)
                        w = w & I::splat(i32(1));
                    covered = covered + w.simd_ne(I {}).select(splat(1), V {});
                }
            }
        }
        return covered * splat(1.f / 16);
    }

    auto radius(Index g, XY delta) const -> V {
        if (words[g] != 2)
            return {};
        const auto left = delta.x.simd_lt(V {});
        return delta.y.simd_lt(V {}).select(left.select(v(g + 11), v(g + 12)), left.select(v(g + 14), v(g + 13)));
    }

    auto inside(Index g, XY p, float inset) const -> Mask {
        const auto x = splat(f(g + 7) + inset), y = splat(f(g + 8) + inset);
        const auto w = splat(f(g + 9) - inset * 2), h = splat(f(g + 10) - inset * 2);
        const auto bounds = p.x.simd_ge(x) & p.y.simd_ge(y) & p.x.simd_lt(x + w) & p.y.simd_lt(y + h);
        if (words[g] == 1 || !bounds.any())
            return bounds;
        const auto rx = w * splat(.5f), ry = h * splat(.5f);
        const XY delta { p.x - x - rx, p.y - y - ry };
        if (words[g] == 3)
            return bounds & (square(delta.x / rx) + square(delta.y / ry)).simd_le(splat(1));
        const auto r = (radius(g, delta) - splat(inset)).max(V {});
        const auto dx = (delta.x.abs() - (rx - r)).max(V {});
        const auto dy = (delta.y.abs() - (ry - r)).max(V {});
        return bounds & (dx * dx + dy * dy).simd_le(r * r);
    }

    static auto axis_hits(V pixel, float scale, float offset, float start, float length) -> V {
        V hits;
        for (int i = 0; i < 4; ++i) {
            const auto value = splat(scale) * (pixel + splat(.125f + i * .25f)) + splat(offset);
            const auto hit = value.simd_ge(splat(start)) & value.simd_lt(splat(start + length));
            hits = hits + hit.select(splat(1), V {});
        }
        return hits;
    }

    auto coverage(Index g, Index x, Index y) const -> V {
        if (!g)
            return splat(1);
        if (words[g] == 4)
            return path(g, x, y);
        const auto width = f(g + 15);
        const auto xs = columns(x);
        if (words[g] == 1 && width == 0 && f(g + 2) == 0 && f(g + 4) == 0) {
            const auto cols = axis_hits(xs, f(g + 1), f(g + 3), f(g + 7), f(g + 9));
            const auto rows = axis_hits(splat(float(y)), f(g + 5), f(g + 6), f(g + 8), f(g + 10));
            return cols * rows * splat(1.f / 16);
        }
        V hits;
        for (int j = 0; j < 4; ++j) {
            for (int i = 0; i < 4; ++i) {
                const auto p = map(g + 1, { xs + splat(.125f + i * .25f), splat(float(y) + .125f + j * .25f) });
                auto hit = inside(g, p, 0);
                if (width > 0)
                    hit = hit & ~inside(g, p, width);
                hits = hits + hit.select(splat(1), V {});
            }
        }
        return hits * splat(1.f / 16);
    }

    auto clip(Index link, Index x, Index y) const -> V {
        auto alpha = splat(1);
        while (link) {
            alpha = alpha * coverage(words[link + 1], x, y);
            link = words[link];
            if (!alpha.simd_gt(V {}).any())
                break;
        }
        return alpha;
    }

    auto blur(Index g, XY center, float sigma) const -> V {
        const auto p = map(g + 1, center);
        const XY half { v(g + 9) * splat(.5f), v(g + 10) * splat(.5f) };
        const XY delta { p.x - v(g + 7) - half.x, p.y - v(g + 8) - half.y };
        V distance;
        if (words[g] == 3) {
            const auto rx = half.x.max(splat(1e-6f)), ry = half.y.max(splat(1e-6f));
            const XY unit { delta.x / rx, delta.y / ry };
            const auto length = (square(unit.x) + square(unit.y)).sqrt();
            const auto grad = (square(unit.x / rx) + square(unit.y / ry)).sqrt();
            const auto nonzero = grad.simd_gt(V {});
            distance = nonzero.select(length * (length - splat(1)) / nonzero.select(grad, splat(1)), -rx.min(ry));
            distance = distance.max((delta.x.abs() - half.x).max(delta.y.abs() - half.y));
        } else {
            const auto r = radius(g, delta);
            const auto dx = delta.x.abs() - (half.x - r), dy = delta.y.abs() - (half.y - r);
            const auto outside = (square(dx.max(V {})) + square(dy.max(V {}))).sqrt();
            distance = outside + dx.max(dy).min(V {}) - r;
        }
        const auto x = (distance / splat(sigma)).max(splat(-3)).min(splat(3));
        const auto tail = splat(1) / (splat(1) + (splat(1.5957691f) * (x + splat(.044715f) * x * x * x)).exp());
        return clamp((tail - splat(.001213f)) / splat(.997574f));
    }

    struct Layers {
        Span backdrop[max_depth], content[max_depth];
    };

    auto shade(Index first, Index count, Index x, Index y, Layers &layers) const -> Span {
        const XY center { columns(x) + splat(.5f), splat(float(y) + .5f) };
        Index depth {};
        Span result;
        for (Index i = 0; i < count; ++i) {
            const auto cmd = words[first + i], op = words[cmd];
            if (op == 4) {
                layers.backdrop[depth++] = result;
                result = {};
                continue;
            }
            if (op == 5) {
                layers.content[depth - 1] = result;
                result = {};
                continue;
            }
            if (op == 6) {
                --depth;
                if (const auto mask = words[cmd + 8])
                    result = layers.content[depth].opacity(mask_alpha(result, mask, words[cmd + 10]));
                const auto src = result.opacity(v(cmd + 7)).opacity(clip(words[cmd + 1], x, y));
                const auto dst = layers.backdrop[depth];
                if (words[cmd + 11]) {
                    auto encoded = [](Span c) {
                        return premultiply(straight(c, true), false);
                    };
                    result = premultiply(straight(over(encoded(src), encoded(dst)), false), true);
                } else
                    result = over(src, dst);
                continue;
            }
            const auto g = words[cmd + 2];
            auto alpha = op == 2 && f(cmd + 8) > 0 ? blur(g, center, f(cmd + 8)) : coverage(g, x, y);
            if (!alpha.simd_gt(V {}).any())
                continue;
            if (op == 2 && words[cmd + 9])
                alpha = alpha * (splat(1) - coverage(words[cmd + 9], x, y));
            if (const auto link = words[cmd + 1]) {
                alpha = alpha * clip(link, x, y);
                if (!alpha.simd_gt(V {}).any())
                    continue;
            }
            auto source = color(cmd + 4);
            if (op == 3)
                source = source.modulate(image(cmd, center));
            if (words[cmd + 3])
                source = source.modulate(gradient(words[cmd + 3], center));
            result = over(source.opacity(alpha), result);
        }
        return result;
    }

    static auto pack(Span value) -> Packed {
        auto byte = [](V c) {
            return (clamp(c) * splat(255) + splat(.5f)).template cast<u8>();
        };
        const auto c = straight(value, true);
        const auto r = byte(c.r), g = byte(c.g), b = byte(c.b), a = byte(c.a);
        const auto [rb0, rb1] = r.interleave(b);
        const auto [ga0, ga1] = g.interleave(a);
        const auto [q0, q1] = rb0.interleave(ga0);
        const auto [q2, q3] = rb1.interleave(ga1);
        return q0.concat(q1).concat(q2.concat(q3));
    }

    void paint(Bitmap &output) const {
        static_assert(tile_size % N == 0);
        const auto size = output.size();
        auto bytes = output.bytes_mut();
        const auto cols = words[2], table = words[3];
        Span previous;
        Packed packed;
        Layers layers;
        for (Index y = 0; y < size.height; ++y) {
            auto row = bytes.subslice(usize(y) * output.stride(), usize(size.width * 4));
            for (Index col = 0; col < cols; ++col) {
                const auto tile = table + 2 * ((y / tile_size) * cols + col);
                const auto first = words[tile], count = words[tile + 1];
                if (!count)
                    continue;
                const auto end = rstd::cmp::min(size.width, (col + 1) * tile_size);
                for (Index x = col * tile_size; x < end; x += N) {
                    const auto result = shade(first, count, x, y, layers);
                    if (!(result == previous)) {
                        packed = pack(result);
                        previous = result;
                    }
                    packed.store_partial(row.subslice(usize(x * 4), usize((end - x) * 4)));
                }
            }
        }
    }
};

template <Index N>
auto render(const Scene &scene) -> Result<Pixels, Error> {
    if (scene.words().is_empty())
        return Err(Error { ErrorKind::Invalid });
    auto bitmap = Bitmap::make(scene.size());
    if (!bitmap)
        return Err(Error { ErrorKind::Limit });
    auto output = bitmap.unwrap();
    Raster<N> { scene.words().as_raw_ptr() }.paint(output);
    return Ok(rstd::move(output));
}
}

auto render_cpu(const Scene &scene) -> Result<Pixels, Error> {
    return render<4>(scene);
}
auto render_cpu_scalar(const Scene &scene) -> Result<Pixels, Error> {
    return render<1>(scene);
}
}
