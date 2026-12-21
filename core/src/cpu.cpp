module;
#include <rstd/macro.hpp>
module vui;
import :cpu;
import :frame.types;
import :memory;
import :paint.path;
import :types;
import licolor;
import rstd;
import vui.path_geometry;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::cpu {
namespace {
constexpr Index tile_size = 16;
constexpr Index samples_per_axis = 4;
constexpr Index tile_samples = tile_size * samples_per_axis;
constexpr Color transparent { 0, 0, 0, 0 };
static_assert(samples_per_axis * samples_per_axis == Coverage::samples_per_pixel);

auto limit_error(ref<str> name, Scalar actual, Scalar maximum) -> Error {
    return { ErrorKind::Limit, Some(Limit { name, actual, maximum }) };
}

auto pixel_count(PixelSize size) -> Result<usize, Error> {
    const auto count = Serial(size.width) * size.height;
    if (count > max_pixels)
        return Err(limit_error("cpu_surface_pixels"_str, count, max_pixels));
    return Ok(usize(count));
}

struct TileGrid {
    Index left {}, top {}, right {}, bottom {};

    static auto clipped(FrameClipBounds bounds, PixelSize size) -> TileGrid {
        auto clamp = [](Scalar coordinate, Index limit) {
            return rstd::cmp::min(Scalar(limit), rstd::cmp::max(Scalar(0), coordinate));
        };
        const auto left = clamp(bounds.left, size.width), right = clamp(bounds.right, size.width);
        const auto top = clamp(bounds.top, size.height), bottom = clamp(bounds.bottom, size.height);
        if (left >= right || top >= bottom)
            return {};
        auto tile_start = [](Scalar coordinate) {
            return Index(coordinate / tile_size) * tile_size;
        };
        auto tile_end = [](Scalar coordinate, Index limit) {
            return rstd::cmp::min(limit, Index(f64(coordinate / tile_size).ceil().to_primitive()) * tile_size);
        };
        return { tile_start(left), tile_start(top), tile_end(right, size.width), tile_end(bottom, size.height) };
    }
};

// Sample centers at (index + 0.5) / samples_per_axis make both axes half-open.
auto sample_boundary(Scalar coordinate, Index first, Index last) -> Index {
    const auto index = f64(coordinate * samples_per_axis - .5).ceil().to_primitive();
    return Index(rstd::cmp::min(Scalar(last), rstd::cmp::max(Scalar(first), index)));
}

struct EdgeRows {
    Point top, bottom;
    Index first, last;
    int winding;
};

struct Raster {
    TileGrid grid;
    MemoryVector<EdgeRows> edges { memory_allocator(MemoryKind::CpuRaster) };
    bool even_odd {};
};

auto prepare(const Path &path, PixelSize size, const PathOptions &options) -> Result<Raster, Error> {
    if (!options.transform.valid())
        return Err(Error { ErrorKind::InvalidTransform });
    if (options.rule != PathFillRule::NonZero && options.rule != PathFillRule::EvenOdd)
        return Err(Error { ErrorKind::InvalidFillRule });
    if (options.stroke && !options.stroke->valid())
        return Err(Error { ErrorKind::InvalidStroke });
    auto flat = path_geometry::flatten(path, options.transform, options.stroke);
    if (flat.is_err()) {
        auto error = rstd::move(flat).unwrap_err();
        return Err(limit_error(error.limit, error.actual, error.maximum));
    }
    auto geometry = rstd::move(flat).unwrap();
    if (geometry.edges.is_empty())
        return Ok(Raster {});
    Raster raster { .grid = TileGrid::clipped(geometry.bounds, size), .even_odd = options.rule == PathFillRule::EvenOdd };
    const auto first_row = raster.grid.top * samples_per_axis, last_row = raster.grid.bottom * samples_per_axis;
    if (first_row == last_row)
        return Ok(rstd::move(raster));
    raster.edges.reserve(geometry.edges.len());
    Serial edge_samples {};
    for (const auto &edge : geometry.edges) {
        const bool down = edge.start_y < edge.end_y;
        const Point a { edge.start_x, edge.start_y }, b { edge.end_x, edge.end_y };
        const auto top = down ? a : b, bottom = down ? b : a;
        const auto first = sample_boundary(top.y, first_row, last_row);
        const auto last = sample_boundary(bottom.y, first_row, last_row);
        if (first == last)
            continue;
        edge_samples += last - first;
        raster.edges.push({ top, bottom, first, last, down ? 1 : -1 });
    }
    if (edge_samples > max_edge_samples)
        return Err(limit_error("cpu_path_edge_samples"_str, edge_samples, max_edge_samples));
    rstd::slice_::sort_unstable_by(raster.edges.as_mut_slice().as_mut_ref(), [](const EdgeRows &a, const EdgeRows &b) {
        return a.first < b.first;
    });
    return Ok(rstd::move(raster));
}

struct Crossing {
    Index sample;
    int delta;
};

struct Subrow {
    MemoryVector<Crossing> crossings { memory_allocator(MemoryKind::CpuRaster) };
    usize next {};
    int winding {};

    void reset() {
        crossings.clear();
        next = {};
        winding = 0;
    }
};

auto crossing_boundary(const EdgeRows &edge, Index subrow, Index left, Index right) -> Index {
    const auto y = (Scalar(subrow) + .5) / samples_per_axis;
    const auto rise = edge.bottom.y - edge.top.y;
    const auto run = (edge.bottom.x - edge.top.x) * (y - edge.top.y);
    const auto stop = sample_boundary(edge.top.x + run / rise, left, right);
    auto before_crossing = [&](Index sample) {
        const auto x = (Scalar(sample) + .5) / samples_per_axis;
        return (x - edge.top.x) * rise < run;
    };
    // Interpolation can round across a sample center. Resolve ties without dividing.
    if (stop > left && !before_crossing(stop - 1))
        return stop - 1;
    if (stop < right && before_crossing(stop))
        return stop + 1;
    return stop;
}

void add_crossings(Subrow *rows, const EdgeRows &edge, Index first_row, Index last_row, Index left, Index right) {
    const auto first = rstd::cmp::max(edge.first, first_row);
    const auto last = rstd::cmp::min(edge.last, last_row);
    for (Index i = first; i < last; ++i) {
        const auto stop = crossing_boundary(edge, i, left, right);
        if (stop == left)
            continue;
        // The ray points right, so crossings beyond the viewport still seed the winding.
        auto &row = rows[i - first_row];
        row.winding += edge.winding;
        if (stop != right)
            row.crossings.push({ stop, -edge.winding });
    }
}

void cover_span(rstd::uint8_t *counts, Index first, Index last) {
    while (first < last) {
        const auto pixel = first / samples_per_axis;
        const auto end = rstd::cmp::min(last, (pixel + 1) * samples_per_axis);
        counts[pixel] += end - first;
        first = end;
    }
}

void raster_row(Subrow *rows, Index y, Index left, Index right, bool even_odd, auto &&emit) {
    const Index first = left * samples_per_axis, last = right * samples_per_axis;
    auto inside = [even_odd](int winding) {
        return even_odd ? winding % 2 != 0 : winding != 0;
    };
    rstd::uint8_t counts[tile_size] {};
    Index uniform {};
    bool has_events {};
    for (Index i {}; i < samples_per_axis; ++i) {
        auto &row = rows[i];
        if (row.next == row.crossings.len() || row.crossings[row.next].sample >= last) {
            if (inside(row.winding))
                uniform += samples_per_axis;
            continue;
        }
        has_events = true;
        Index from = first;
        while (row.next < row.crossings.len() && row.crossings[row.next].sample < last) {
            const auto &crossing = row.crossings[row.next++];
            if (inside(row.winding))
                cover_span(counts, from - first, crossing.sample - first);
            row.winding += crossing.delta;
            from = crossing.sample;
        }
        if (inside(row.winding))
            cover_span(counts, from - first, last - first);
    }
    if (uniform || has_events) {
        for (Index x = left; x < right; ++x) {
            const auto count = uniform + counts[x - left];
            if (count)
                emit(x, y, rstd::uint8_t(count));
        }
    }
}

void paint_tiles(const Raster &raster, auto &&emit) {
    if (raster.edges.is_empty())
        return;
    const auto &grid = raster.grid;
    MemoryVector<usize> active { memory_allocator(MemoryKind::CpuRaster) };
    usize next {};
    Subrow rows[tile_samples];
    for (Index top = grid.top; top < grid.bottom; top += tile_size) {
        const auto bottom = rstd::cmp::min(top + tile_size, grid.bottom);
        const auto first = top * samples_per_axis, last = bottom * samples_per_axis;
        active.retain([&](usize index) {
            return raster.edges[index].last > first;
        });
        while (next < raster.edges.len() && raster.edges[next].first < last)
            active.push(usize(next++));
        if (active.is_empty())
            continue;
        for (Index i {}; i < last - first; ++i)
            rows[i].reset();
        for (const auto index : active)
            add_crossings(rows, raster.edges[index], first, last, grid.left * samples_per_axis, grid.right * samples_per_axis);
        for (Index i {}; i < last - first; ++i) {
            rstd::slice_::sort_unstable_by(rows[i].crossings.as_mut_slice().as_mut_ref(), [](const Crossing &a, const Crossing &b) {
                return a.sample < b.sample;
            });
        }
        for (Index left = grid.left; left < grid.right; left += tile_size) {
            const auto right = rstd::cmp::min(left + tile_size, grid.right);
            for (Index y = top; y < bottom; ++y)
                raster_row(rows + (y - top) * samples_per_axis, y, left, right, raster.even_odd, emit);
        }
    }
}
} // namespace

auto rasterize(const Path &path, PixelSize size, const PathOptions &options) -> Result<Coverage, Error> {
    const auto count = rstd_try(pixel_count(size));
    const auto raster = rstd_try(prepare(path, size, options));
    MemoryVector<rstd::uint8_t> samples { memory_allocator(MemoryKind::CpuRaster) };
    samples.resize(count, 0);
    paint_tiles(raster, [&](Index x, Index y, rstd::uint8_t coverage) {
        samples[usize(y * size.width + x)] = coverage;
    });
    return Ok(Coverage(size, rstd::move(samples)));
}

Surface::Surface(Surface &&other) noexcept
    : size_(rstd::exchange(other.size_, {})), pixels_(rstd::move(other.pixels_)) {}

auto Surface::operator=(Surface &&other) noexcept -> Surface & {
    if (this != &other) {
        size_ = rstd::exchange(other.size_, {});
        pixels_ = rstd::move(other.pixels_);
    }
    return *this;
}

auto Surface::create(PixelSize size) -> Result<Surface, Error> {
    const auto count = rstd_try(pixel_count(size));
    MemoryVector<Color> pixels { memory_allocator(MemoryKind::CpuRaster) };
    pixels.resize(count, transparent);
    return Ok(Surface(size, rstd::move(pixels)));
}

auto Surface::render_paths(const DisplayList &list, PixelSize size) -> Result<Surface, Error> {
    struct Scope {
        Transform transform;
        Option<Surface> parent;
        float opacity { 1 };
        LayerColorSpace blend_space { LayerColorSpace::LinearRgb };
    };
    Vec<Scope> stack;
    Transform transform;
    auto surface = rstd_try(create(size));
    const auto count = surface.pixels_.len().to_primitive();
    Index layers {};
    for (const auto &op : list.operations()) {
        if (op.is_Save()) {
            stack.push({ transform });
        } else if (op.is_SaveLayer()) {
            const auto &paint = op.as_SaveLayer().paint;
            if (paint.blend != LayerBlend::Normal || paint.mask != MaskMode::None || paint.filter || paint.region)
                return Err(Error { ErrorKind::Unsupported });
            if (count > max_pixels / (++layers + 1))
                return Err(limit_error("cpu_surface_pixels"_str, Scalar(count) * (layers + 1), max_pixels));
            stack.push({ transform, Some(rstd::move(surface)), float(paint.opacity), paint.blend_space });
            surface = rstd_try(create(size));
        } else if (op.is_Restore()) {
            auto saved = stack.pop().unwrap();
            transform = saved.transform;
            if (saved.parent) {
                --layers;
                for (usize i; i < surface.pixels_.len(); ++i) {
                    const auto src = surface.pixels_[i].opacity(saved.opacity);
                    auto &dst = saved.parent->pixels_[i];
                    if (src.a == 0)
                        continue;
                    const auto remaining = 1 - src.a;
                    if (saved.blend_space == LayerColorSpace::Srgb && remaining > 0 && dst.a > 0) {
                        const auto encoded = [](Color c) {
                            return licolor::to_encoded(licolor::LinearSrgb { f64(c.r / c.a), f64(c.g / c.a), f64(c.b / c.a) });
                        };
                        const auto s = encoded(src), d = encoded(dst);
                        const auto a = src.a + dst.a * remaining;
                        const auto ratio = f64(src.a / a);
                        const auto channel = [ratio](f64 fore, f64 back) {
                            return back + (fore - back) * ratio;
                        };
                        const auto rgb = licolor::to_linear(licolor::Srgb { channel(s.r, d.r), channel(s.g, d.g), channel(s.b, d.b) });
                        dst = { float(rgb.r.to_primitive()) * a, float(rgb.g.to_primitive()) * a, float(rgb.b.to_primitive()) * a, a };
                        continue;
                    }
                    dst = { src.r + dst.r * remaining, src.g + dst.g * remaining, src.b + dst.b * remaining, src.a + dst.a * remaining };
                }
                surface = rstd::move(saved.parent).unwrap();
            }
        } else if (op.is_Transform()) {
            transform = transform * op.as_Transform().value;
        } else if (op.is_Clip()) {
            const auto &clip = op.as_Clip().value;
            if (transform != Transform {} || clip.kind != ShapeKind::Rectangle ||
                clip.bounds != Rect { 0, 0, Scalar(size.width), Scalar(size.height) })
                return Err(Error { ErrorKind::Unsupported });
        } else if (op.is_Path()) {
            const auto &path = op.as_Path();
            if (path.gradient || path.color_source != DrawColorSource::Fixed)
                return Err(Error { ErrorKind::Unsupported });
            PathOptions options { .transform = transform, .rule = path.rule };
            if (path.stroke)
                options.stroke = Some(path.stroke->clone());
            rstd_try(surface.draw_path(path.path, path.color, options));
        } else {
            return Err(Error { ErrorKind::Unsupported });
        }
    }
    return Ok(rstd::move(surface));
}

auto Surface::clear() -> void {
    for (usize i {}; i < pixels_.len(); ++i)
        pixels_[i] = transparent;
}

auto Surface::draw_path(const Path &path, Color color, const PathOptions &options) -> Result<empty, Error> {
    if (!color.valid())
        return Err(Error { ErrorKind::InvalidColor });
    const auto raster = rstd_try(prepare(path, size_, options));
    if (color.a != 0) {
        paint_tiles(raster, [&](Index x, Index y, rstd::uint8_t samples) {
            const float coverage = float(samples) / Coverage::samples_per_pixel;
            const float remaining = 1 - color.a * coverage;
            auto &dst = pixels_[usize(y * size_.width + x)];
            dst = { color.r * coverage + dst.r * remaining, color.g * coverage + dst.g * remaining, color.b * coverage + dst.b * remaining, color.a * coverage + dst.a * remaining };
        });
    }
    return Ok(empty {});
}
} // namespace vui::cpu
