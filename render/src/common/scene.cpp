module vui.render;
import :common.scene;
import vui;
import vui.glyph_coverage;
import vui.path_geometry;
import vectext;
import licolor;
import rstd;

using namespace rstd::prelude;

namespace vui::canvas {
namespace {
constexpr Index max_words = 32 * 1024 * 1024;
constexpr Index max_commands = 512 * 1024;
constexpr Index max_clips = 64;
constexpr Index max_extent = 16384;
constexpr Index max_pixels = 64 * 1024 * 1024;
using Bounds = FrameClipBounds;
enum class Op : Index { Fill = 1, Shadow, Image, Begin, Mask, End };

auto unite(Bounds lhs, Bounds rhs) -> Bounds {
    if (lhs.empty())
        return rhs;
    if (rhs.empty())
        return lhs;
    return { rstd::cmp::min(lhs.left, rhs.left), rstd::cmp::min(lhs.top, rhs.top),
             rstd::cmp::max(lhs.right, rhs.right), rstd::cmp::max(lhs.bottom, rhs.bottom) };
}

auto extent(Rect r, Transform t) -> Bounds {
    const auto a = t.map({ r.x, r.y });
    const auto x = t.a * r.width, y = t.b * r.width, u = t.c * r.height, v = t.d * r.height;
    return { a.x + rstd::cmp::min(x, 0.) + rstd::cmp::min(u, 0.),
             a.y + rstd::cmp::min(y, 0.) + rstd::cmp::min(v, 0.),
             a.x + rstd::cmp::max(x, 0.) + rstd::cmp::max(u, 0.),
             a.y + rstd::cmp::max(y, 0.) + rstd::cmp::max(v, 0.) };
}

auto ceil_index(Scalar x) -> Index { return Index(f64(x).ceil().to_primitive()); }

struct Entry {
    Index address {};
    Bounds bounds;
};
struct ClipEntry {
    Entry clip;
    Index depth {};
    Transform parent;
};
struct Bitmap {
    Index pixels {}, width {}, height {}, mode {};
    Point origin;
};
struct GlyphKey {
    Serial font;
    Index glyph;
    Scalar scale;
    vectext::GlyphRasterOptions options;
    vectext::GlyphForeground foreground;
    bool color;
    auto operator==(const GlyphKey &) const -> bool = default;
};
struct CachedGlyph {
    GlyphKey key;
    Bitmap bitmap;
};

struct Encoder {
    const FramePlan &frame;
    PixelSize size;
    Transform raster;
    Bounds screen;
    Vec<Index> words;
    Vec<Entry> commands;
    Vec<ClipEntry> clips;
    rstd::collections::HashMap<Serial, Index> images;
    rstd::collections::HashMap<Serial, CachedGlyph> glyphs;
    Index pass {}, draw {};
    Option<Error> failure;

    void fail(ErrorKind kind) {
        if (!failure)
            failure = Some(Error { kind, pass, draw });
    }

    auto allocate(Serial count) -> Index {
        const Index base(words.len().to_primitive());
        if (count > max_words - base)
            fail(ErrorKind::Limit);
        if (failure)
            return 0;
        words.resize(usize(base + count), Index {});
        return base;
    }

    void put(Index at, Index value) {
        if (!failure)
            words[usize(at)] = value;
    }
    void number(Index at, Scalar value) {
        const auto f = float(value);
        if (!finite(f))
            fail(ErrorKind::Limit);
        put(at, __builtin_bit_cast(Index, f));
    }
    void matrix(Index at, Transform t) {
        number(at, t.a);
        number(at + 1, t.c);
        number(at + 2, t.tx);
        number(at + 3, t.b);
        number(at + 4, t.d);
        number(at + 5, t.ty);
    }
    void rectangle(Index at, Rect r) {
        number(at, r.x);
        number(at + 1, r.y);
        number(at + 2, r.width);
        number(at + 3, r.height);
    }

    auto command(Op op, Bounds bounds, Index clip = 0, Index geometry = 0, Color color = {}, Index gradient = 0,
                 Index extra = 0) -> Index {
        if (commands.len() >= usize(max_commands))
            fail(ErrorKind::Limit);
        const auto addr = allocate(8 + extra);
        if (failure)
            return 0;
        put(addr, Index(op));
        put(addr + 1, clip);
        put(addr + 2, geometry);
        put(addr + 3, gradient);
        number(addr + 4, color.r);
        number(addr + 5, color.g);
        number(addr + 6, color.b);
        number(addr + 7, color.a);
        commands.push({ addr, bounds });
        return addr;
    }

    // Each table entry starts as a count and becomes a stable span of word offsets.
    template <class Visit>
    void bin(Index table, Index count, Visit visit) {
        if (failure)
            return;
        Index total {};
        visit([&](Index bucket, Index) {
            if (total >= max_words - words.len().to_primitive()) {
                fail(ErrorKind::Limit);
                return;
            }
            ++words[usize(table + bucket * 2)];
            ++total;
        });
        const auto base = allocate(total);
        if (failure)
            return;
        Index first = base;
        for (Index i {}; i < count; ++i) {
            auto &entry = words[usize(table + i * 2)];
            const auto n = entry;
            entry = first;
            first += n;
        }
        visit([&](Index bucket, Index address) {
            const auto at = table + bucket * 2;
            const auto offset = words[usize(at)] + words[usize(at + 1)]++;
            words[usize(offset)] = address;
        });
    }

    void tiles() {
        const auto cols = (size.width + tile_size - 1) / tile_size;
        const auto rows = (size.height + tile_size - 1) / tile_size;
        const auto table = allocate(2 * cols * rows);
        put(0, size.width);
        put(1, size.height);
        put(2, cols);
        put(3, table);
        bin(table, cols * rows, [&](auto add) {
            for (const auto &cmd : commands) {
                const auto b = cmd.bounds;
                if (b.empty())
                    continue;
                if (!(b.left >= 0 && b.top >= 0 && b.right <= size.width && b.bottom <= size.height)) {
                    fail(ErrorKind::Limit);
                    return;
                }
                const Index x0 = Index(b.left) / tile_size, y0 = Index(b.top) / tile_size;
                const Index x1 = ceil_index(b.right / tile_size), y1 = ceil_index(b.bottom / tile_size);
                for (Index y = y0; y < y1 && !failure; ++y)
                    for (Index x = x0; x < x1; ++x)
                        add(y * cols + x, cmd.address);
                if (failure)
                    return;
            }
        });
    }

    auto shape(Shape value, Transform t, Scalar border = 0) -> Index {
        const auto inverse = t.inverse();
        if (!inverse) {
            fail(ErrorKind::Invalid);
            return 0;
        }
        const auto addr = allocate(16);
        put(addr, 1 + Index(value.kind));
        matrix(addr + 1, *inverse);
        rectangle(addr + 7, value.bounds);
        number(addr + 11, value.radii.top_left);
        number(addr + 12, value.radii.top_right);
        number(addr + 13, value.radii.bottom_right);
        number(addr + 14, value.radii.bottom_left);
        number(addr + 15, border);
        return addr;
    }

    auto path(const Path &value, Transform t, PathFillRule rule, Bounds area,
              const Option<PathStroke> &stroke = {}) -> Entry {
        auto flat = path_geometry::flatten(value, t, stroke, raster.a, raster.d);
        if (flat.is_err()) {
            fail(ErrorKind::Limit);
            return {};
        }
        const auto geometry = rstd::move(flat).unwrap();
        const auto bounds = geometry.bounds.intersect(area);
        if (bounds.empty())
            return {};
        const Index top(bounds.top), bottom = ceil_index(bounds.bottom);
        const auto addr = allocate(5);
        const auto table = allocate(2 * (bottom - top));
        put(addr, 4);
        put(addr + 1, rule == PathFillRule::EvenOdd);
        put(addr + 2, top);
        put(addr + 3, bottom);
        put(addr + 4, table);
        const auto edge_base = Index(words.len().to_primitive());
        for (const auto &e : geometry.edges) {
            if (e.start_y == e.end_y)
                continue;
            const auto p = allocate(4);
            if (failure)
                return {};
            number(p, e.start_x);
            number(p + 1, e.start_y);
            number(p + 2, e.end_x);
            number(p + 3, e.end_y);
        }
        bin(table, bottom - top, [&](auto add) {
            auto p = edge_base;
            for (const auto &e : geometry.edges) {
                if (e.start_y == e.end_y)
                    continue;
                const auto first = rstd::cmp::max(Scalar(top), Scalar(rstd::cmp::min(e.start_y, e.end_y)));
                const auto last = rstd::cmp::min(Scalar(bottom), Scalar(rstd::cmp::max(e.start_y, e.end_y)));
                if (first < last) {
                    const auto end = ceil_index(last);
                    for (Index y = Index(first); y < end; ++y)
                        add(y - top, p);
                }
                if (failure)
                    return;
                p += 4;
            }
        });
        return { addr, bounds };
    }

    auto clip(Index index, Transform parent, Index depth = 0) -> ClipEntry {
        if (index == no_clip)
            return { { 0, screen } };
        if (depth >= max_clips || usize(index) >= clips.len()) {
            fail(ErrorKind::Limit);
            return {};
        }
        auto &cached = clips[usize(index)];
        if (cached.depth && cached.parent == parent)
            return cached;
        const auto &item = frame.clips()[usize(index)];
        const auto previous = clip(item.parent, parent, depth + 1);
        if (previous.depth >= max_clips)
            fail(ErrorKind::Limit);
        if (failure || previous.clip.bounds.empty())
            return {};
        const auto t = parent * item.transform;
        Entry geometry;
        if (item.path) {
            if (item.path->kind() == PathClipKind::Empty)
                return {};
            if (item.path->kind() != PathClipKind::Path) {
                fail(ErrorKind::Unsupported);
                return {};
            }
            geometry = path(item.path->geometry(), t * item.path->transform(), item.path->rule(), previous.clip.bounds);
        } else {
            geometry = { shape(item.shape, t), extent(item.shape.bounds, t).intersect(previous.clip.bounds) };
        }
        const auto addr = allocate(2);
        put(addr, previous.clip.address);
        put(addr + 1, geometry.address);
        cached = { { addr, geometry.bounds }, previous.depth + 1, parent };
        return cached;
    }

    auto gradient(const GradientPaint &paint, Transform t) -> Index {
        const auto &g = paint.gradient;
        const auto mapping = g.mapping(t * paint.transform);
        if (!mapping) {
            fail(ErrorKind::Invalid);
            return 0;
        }
        const auto stops = g.stops();
        if (stops.len() > usize(Gradient::max_stops)) {
            fail(ErrorKind::Limit);
            return 0;
        }
        if (mapping->tangent_periodic) {
            fail(ErrorKind::Unsupported);
            return 0;
        }
        const auto addr = allocate(14 + 5 * stops.len().to_primitive());
        put(addr, g.kind() == GradientKind::Linear ? 1 : 2);
        matrix(addr + 1, mapping->to_gradient);
        number(addr + 7, mapping->direction.x);
        number(addr + 8, mapping->direction.y);
        number(addr + 9, mapping->start_radius);
        number(addr + 10, mapping->end_radius - mapping->start_radius);
        const bool constant = g.kind() == GradientKind::Linear && mapping->direction == Point {};
        put(addr + 11, constant ? 0 : Index(g.spread()));
        put(addr + 12, g.interpolation() == GradientInterpolation::Srgb);
        put(addr + 13, Index(stops.len().to_primitive()));
        auto at = addr + 14;
        for (const auto &stop : stops) {
            const auto c = stop.channels(g.interpolation());
            number(at, stop.offset);
            number(at + 1, c.r);
            number(at + 2, c.g);
            number(at + 3, c.b);
            number(at + 4, c.a);
            at += 5;
        }
        return addr;
    }

    auto fill(Entry geometry, Index clipping, Transform transform, const auto &paint) -> Bounds {
        if (failure || geometry.bounds.empty())
            return {};
        const auto g = paint.gradient ? gradient(*paint.gradient, transform) : 0;
        command(Op::Fill, geometry.bounds, clipping, geometry.address,
                paint.gradient ? paint.gradient->modulation : paint.color, g);
        return geometry.bounds;
    }

    auto shadow(const auto &value, Transform t, Entry clipping) -> Bounds {
        const auto b = extent(value.bounds, t).intersect(clipping.bounds);
        if (b.empty())
            return {};
        auto caster = value.shape;
        Index occluder {};
        if (value.outer) {
            occluder = shape(value.shape, t);
            caster.bounds.x = value.bounds.x + value.sigma * 3;
            caster.bounds.y = value.bounds.y + value.sigma * 3;
        }
        const auto addr = command(Op::Shadow, b, clipping.address, shape(caster, t), value.color, 0, 2);
        number(addr + 8, value.sigma);
        put(addr + 9, occluder);
        return b;
    }

    auto pack(slice<unsigned char> bytes, Index w, Index h, Index mode, Point origin = {}) -> Bitmap {
        if (!w || !h)
            return {};
        const Serial count = Serial(w) * h;
        const Index channels = mode == 1 ? 1 : 4;
        if (count > max_words || bytes.len() != usize(count * channels)) {
            fail(ErrorKind::Limit);
            return {};
        }
        // Glyphs need a transparent texel for bilinear sampling beyond the ink bounds.
        const Index pad = mode == 0 ? 0 : 1;
        const auto width = w + 2 * pad, height = h + 2 * pad;
        const auto addr = allocate(Serial(width) * height);
        if (failure)
            return {};
        for (Index y {}; y < h; ++y) {
            const auto *src = bytes.as_raw_ptr() + y * w * channels;
            auto *row = words.data() + addr + (y + pad) * width + pad;
            if (channels == 1) {
                for (Index x {}; x < w; ++x)
                    row[x] = Index(glyph_coverage::uniform(src[x])) << 24;
            } else {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
                __builtin_memcpy(row, src, 4 * w);
#else
                for (Index x {}; x < w; ++x, src += 4)
                    row[x] = Index(src[0]) | Index(src[1]) << 8 | Index(src[2]) << 16 | Index(src[3]) << 24;
#endif
            }
        }
        return { addr, width, height, mode, { origin.x - pad, origin.y - pad } };
    }

    auto sample(Bitmap bitmap, Rect dest, Rect source, bool linear, Color tint, Transform t, Entry clipping,
                bool clamp_source = true) -> Bounds {
        const auto b = extent(dest, t).intersect(clipping.bounds);
        if (b.empty() || !bitmap.width || !bitmap.height || failure)
            return {};
        auto inverse = t.inverse();
        if (!inverse || float(source.x + source.width) <= float(source.x) ||
            float(source.y + source.height) <= float(source.y)) {
            fail(ErrorKind::Invalid);
            return {};
        }
        const auto sx = source.width / dest.width, sy = source.height / dest.height;
        const auto mapping = Transform { sx, 0, 0, sy, source.x - sx * dest.x, source.y - sy * dest.y } * *inverse;
        const auto addr = command(Op::Image, b, clipping.address, shape(Shape::rectangle(dest), t), tint, 0, 15);
        matrix(addr + 8, mapping);
        put(addr + 14, bitmap.width);
        put(addr + 15, bitmap.height);
        put(addr + 16, bitmap.pixels);
        put(addr + 17, linear);
        put(addr + 18, bitmap.mode);
        rectangle(addr + 19, clamp_source ? source : Rect { 0, 0, Scalar(bitmap.width), Scalar(bitmap.height) });
        return b;
    }

    auto image(const auto &value, Transform parent, Entry clipping) -> Bounds {
        const auto &data = value.data;
        if (!data.valid() || !data.valid_source(value.source)) {
            fail(ErrorKind::Invalid);
            return {};
        }
        if (value.blend != ImageBlend::SourceOver || value.radial.amount != 1 ||
            value.edges != ImageEdges::All || data.format() != ImageFormat::Rgba8Srgb ||
            data.texture_options() != ImageTextureOptions {}) {
            fail(ErrorKind::Unsupported);
            return {};
        }
        const auto t = parent * value.transform;
        const auto destination = value.snap_to_pixel
                                     ? image_raster_destination(value.destination, value.transform, raster.a, raster.d)
                                     : value.destination;
        if (extent(destination, t).intersect(clipping.bounds).empty())
            return {};
        Bitmap bitmap { 0, data.width(), data.height(), 0 };
        if (auto hit = images.get(data.id())) {
            bitmap.pixels = **hit;
        } else {
            bitmap = pack(data.pixels(), bitmap.width, bitmap.height, 0);
            images.insert(data.id(), bitmap.pixels);
        }
        return sample(bitmap, destination, value.source, value.sampling == ImageSampling::Linear, value.tint,
                      t, clipping, value.clamp_source);
    }

    auto glyph(const vectext::FontInstance &font, GlyphKey key) -> Bitmap {
        const auto slot = key.font * 0x9e3779b97f4a7c15ull + key.glyph * 4u + key.options.x_phase;
        if (auto hit = glyphs.get(slot); hit && (*hit)->key == key)
            return (*hit)->bitmap;
        Bitmap result;
        if (key.color) {
            auto resolved = font.rasterize_color(key.glyph, key.scale, key.options, key.foreground);
            if (resolved.is_err()) {
                fail(ErrorKind::Text);
                return {};
            }
            if (auto bitmap = rstd::move(resolved).unwrap()) {
                result = pack(bitmap->rgba.as_slice(), bitmap->width, bitmap->height, 2,
                              { bitmap->origin.x, bitmap->origin.y });
            }
        }
        if (!result.mode) {
            auto resolved = font.rasterize(key.glyph, key.scale, key.options);
            if (resolved.is_err()) {
                fail(ErrorKind::Text);
                return {};
            }
            const auto bitmap = rstd::move(resolved).unwrap();
            result = pack(bitmap.coverage.as_slice(), bitmap.width, bitmap.height, 1,
                          { bitmap.origin.x, bitmap.origin.y });
        }
        glyphs.insert(slot, CachedGlyph { key, result });
        return result;
    }

    auto text(const auto &value, Transform t, Entry clipping) -> Bounds {
        if (clipping.bounds.empty())
            return {};
        if (value.effects.outline_width > 0) {
            fail(ErrorKind::Unsupported);
            return {};
        }
        const auto scale = t.max_scale();
        if (!(scale > 0 && scale <= 64)) {
            fail(ErrorKind::Limit);
            return {};
        }
        const auto inverse = t.inverse();
        if (!inverse)
            return {};
        const auto bitmap_scale = rstd::cmp::max(1., f64(scale * 1024).round().to_primitive()) / 1024.;
        const auto &effects = value.effects;
        Bounds bounds;
        for (bool shadow : { true, false }) {
            if (shadow && !effects.shadow_color.a)
                continue;
            const auto offset = shadow ? effects.shadow_offset : Point {};
            for (const auto &item : value.layout.glyphs()) {
                if (failure)
                    return {};
                if (!item.drawable)
                    continue;
                const auto paint = shadow ? effects.shadow_color : value.colors.color(item.byte_start, value.color);
                auto ink = paint.modulate(value.tint);
                if (!ink.a)
                    continue;
                const auto &font = value.layout.fonts()[usize(item.font)];
                const bool color = !shadow && font.glyph_color(item.glyph) == vectext::GlyphColor::Color;
                GlyphKey key { font.id(), item.glyph, bitmap_scale, {}, {}, color };
                if (color && font.color_uses_foreground(item.glyph)) {
                    const auto c = licolor::to_encoded(licolor::LinearSrgb {
                        f64(ink.r / ink.a), f64(ink.g / ink.a), f64(ink.b / ink.a) });
                    const auto bytes = licolor::encode_srgba8({ c, f64(1) });
                    key.foreground = { bytes.r.to_primitive(), bytes.g.to_primitive(), bytes.b.to_primitive() };
                }
                Point anchor { value.origin.x + item.position.x + offset.x, value.origin.y + item.position.y + offset.y };
                Point basis { bitmap_scale, bitmap_scale };
                if (font.supports_raster_options() && !value.local_raster && t.b == 0 && t.c == 0 &&
                    t.a > 0 && t.a == t.d && !color) {
                    key.options = font.native_raster_options(value.layout.hinting(), frame.surface().scale);
                    const auto pen = t.map(anchor);
                    auto x = f64(pen.x + .5).floor().to_primitive();
                    if (key.options.supports_x_phase()) {
                        const auto quarter = f64(4 * pen.x + .5).floor().to_primitive();
                        x = f64(quarter / 4).floor().to_primitive();
                        if (!finite(quarter)) {
                            fail(ErrorKind::Limit);
                            return {};
                        }
                        key.options.x_phase = Index(quarter - x * 4);
                    }
                    anchor = inverse->map({ x, f64(pen.y + .5).floor().to_primitive() });
                    basis = { t.a, t.d };
                }
                const auto bitmap = glyph(font, key);
                if (!bitmap.width || !bitmap.height)
                    continue;
                if (bitmap.mode == 2)
                    ink = { ink.a, ink.a, ink.a, ink.a };
                const Rect dest { anchor.x + bitmap.origin.x / basis.x, anchor.y + bitmap.origin.y / basis.y,
                                  bitmap.width / basis.x, bitmap.height / basis.y };
                const Rect source { 0, 0, Scalar(bitmap.width), Scalar(bitmap.height) };
                bounds = unite(bounds, sample(bitmap, dest, source, true, ink, t, clipping));
            }
        }
        return bounds;
    }

    auto layer(const auto &v, Transform parent, Entry clipping, Index depth) -> Bounds {
        if (v.blend != LayerBlend::Normal || v.filter) {
            fail(ErrorKind::Unsupported);
            return {};
        }
        if (depth >= max_depth) {
            fail(ErrorKind::Limit);
            return {};
        }
        const auto first = commands.len();
        command(Op::Begin, {});
        auto b = paint(v.source_pass, parent * v.source_to_parent, clipping.bounds, depth + 1);
        const auto mask = commands.len();
        if (v.mask != MaskMode::None) {
            command(Op::Mask, {});
            b = unite(b, paint(v.mask_pass, parent, clipping.bounds, depth + 1));
        }
        if (failure)
            return {};
        // All layer markers must be present in every tile containing any of its child commands.
        commands[first].bounds = b;
        if (v.mask != MaskMode::None)
            commands[mask].bounds = b;
        const auto addr = command(Op::End, b, clipping.address, 0, { 0, 0, 0, float(v.opacity) }, 0, 4);
        put(addr + 8, Index(v.mask));
        put(addr + 9, Index(v.blend));
        put(addr + 10, Index(v.mask_space));
        put(addr + 11, Index(v.blend_space));
        return b;
    }

    auto emit(const FrameDraw &item, Transform parent, Bounds area, Index depth) -> Bounds {
        auto clipping = [&](Index index) {
            auto result = clip(index, parent).clip;
            result.bounds = result.bounds.intersect(area);
            return result;
        };
        if (item.is_Composite()) {
            const auto &v = item.as_Composite();
            return layer(v, parent, clipping(v.clip), depth);
        }
        if (item.is_Shape()) {
            const auto &v = item.as_Shape();
            const auto t = parent * v.transform;
            const auto c = clipping(v.clip);
            const auto b = extent(v.shape.bounds, t).intersect(c.bounds);
            if (b.empty() || !t.is_invertible())
                return {};
            return fill({ shape(v.shape, t, v.border_width), b }, c.address, t, v);
        }
        if (item.is_Path()) {
            const auto &v = item.as_Path();
            const auto t = parent * v.transform;
            const auto c = clipping(v.clip);
            if (c.bounds.empty())
                return {};
            return fill(path(v.path, t, v.rule, c.bounds, v.stroke), c.address, t, v);
        }
        if (item.is_ShapeShadow()) {
            const auto &v = item.as_ShapeShadow();
            return shadow(v, parent * v.transform, clipping(v.clip));
        }
        if (item.is_Image()) {
            const auto &v = item.as_Image();
            return image(v, parent, clipping(v.clip));
        }
        if (item.is_Text()) {
            const auto &v = item.as_Text();
            return text(v, parent * v.transform, clipping(v.clip));
        }
        fail(ErrorKind::Unsupported);
        return {};
    }

    auto paint(Index id, Transform parent, Bounds area, Index depth) -> Bounds {
        if (usize(id) >= frame.pass_count() || !parent.valid()) {
            fail(ErrorKind::Invalid);
            return {};
        }
        if (failure || area.empty())
            return {};
        const auto outer_pass = pass, outer_draw = draw;
        pass = id;
        draw = 0;
        Bounds b;
        for (const auto &item : frame.draws(id)) {
            b = unite(b, emit(item, parent, area, depth));
            if (failure)
                break;
            ++draw;
        }
        pass = outer_pass;
        draw = outer_draw;
        return b;
    }

    auto run() -> Result<Vec<Index>, Error> {
        if (frame.clips().len() > usize(max_commands))
            return Err(Error { ErrorKind::Limit });
        clips.resize(frame.clips().len(), ClipEntry {});
        allocate(4);
        paint(0, raster, screen, 0);
        if (!failure)
            tiles();
        if (failure)
            return Err(*failure);
        return Ok(rstd::move(words));
    }
};
} // namespace

auto plan(DisplayList list, SurfaceInfo target, Color current) -> Result<FramePlan, Error> {
    if (!target.valid() || !current.valid())
        return Err(Error { ErrorKind::Invalid });
    RenderScene scene(1);
    TransactionBuilder edit({ 1, 0, 1, 1 });
    constexpr RenderId root { 1, 0, 1 };
    RenderProperties properties;
    properties.paint_color = current;
    edit.create(root, properties, rstd::move(list));
    edit.root(Some(RenderId(root)));
    if (scene.apply(rstd::move(edit).finish()).is_err())
        return Err(Error { ErrorKind::Invalid });
    auto result = FramePlanner {}.build(scene, target, 1);
    if (result.is_err()) {
        const auto error = rstd::move(result).unwrap_err();
        return Err(Error { error == FrameError::Limit ? ErrorKind::Limit : ErrorKind::Invalid });
    }
    return Ok(rstd::move(result).unwrap());
}

auto encode(const FramePlan &frame) -> Result<Scene, Error> {
    const auto surface = frame.surface();
    const auto raster = surface.raster_size();
    const auto logical = surface.logical_size;
    if (!surface.valid() || logical.width <= 0 || logical.height <= 0 || raster.width <= 0 || raster.height <= 0)
        return Err(Error { ErrorKind::Invalid });
    if (raster.width > max_extent || raster.height > max_extent || raster.width * raster.height > max_pixels)
        return Err(Error { ErrorKind::Limit });
    Encoder encoder { frame, { Index(raster.width), Index(raster.height) },
                      { raster.width / logical.width, 0, 0, raster.height / logical.height },
                      { 0, 0, raster.width, raster.height } };
    auto result = encoder.run();
    if (result.is_err())
        return Err(rstd::move(result).unwrap_err());
    return Ok(Scene(rstd::move(result).unwrap()));
}

auto encode(DisplayList list, SurfaceInfo target, Color current) -> Result<Scene, Error> {
    auto result = plan(rstd::move(list), target, current);
    if (result.is_err())
        return Err(rstd::move(result).unwrap_err());
    return encode(rstd::move(result).unwrap());
}
} // namespace vui::canvas
