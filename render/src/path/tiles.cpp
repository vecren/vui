module;
#include <rstd/macro.hpp>
module vui.render;
import :path;
import :path.tiles;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::gpu::detail {
namespace {
constexpr Index tile_size = 16;
constexpr Index subrows_per_pixel = 4;
constexpr Index subrows_per_tile = tile_size * subrows_per_pixel;

struct TileGrid {
    Index left {}, top {}, width {}, height {};

    auto from_bounds(FrameClipBounds bounds, PixelSize extent) -> void {
        auto clamped = [](Scalar coordinate, Index limit) {
            return rstd::cmp::max(Scalar(0), rstd::cmp::min(coordinate, Scalar(limit)));
        };
        const auto x0 = clamped(bounds.left - 1, extent.width);
        const auto y0 = clamped(bounds.top - 1, extent.height);
        const auto x1 = clamped(bounds.right + 1, extent.width);
        const auto y1 = clamped(bounds.bottom + 1, extent.height);
        if (x1 <= x0 || y1 <= y0)
            return;
        left = Index(f64(x0 / tile_size).floor().to_primitive());
        top = Index(f64(y0 / tile_size).floor().to_primitive());
        width = Index(f64(x1 / tile_size).ceil().to_primitive()) - left;
        height = Index(f64(y1 / tile_size).ceil().to_primitive()) - top;
    }
};

struct Words {
    Vec<PathEdge> &output;
    usize first, limit;
    bool keep {};

    ~Words() {
        if (!keep)
            output.truncate(first);
    }

    auto required(Serial count) const -> Result<usize, Error> {
        const Serial total = output.len().to_primitive() + count;
        if (total > limit.to_primitive())
            return Err(Error::limit_exceeded("path_tile_storage_words"_str, total, limit));
        return Ok(usize(total));
    }

    auto append(usize count) -> Result<usize, Error> {
        const auto offset = output.len() - first;
        const auto total = rstd_try(required(count.to_primitive()));
        output.resize(total, {});
        return Ok(usize(offset));
    }

    auto operator[](usize index) -> PathEdge & { return output[first + index]; }
};

struct EdgeRows {
    Index edge, first, last;
};

auto sample_boundary(float y, Index first, Index last) -> Index {
    const auto at = f64(Scalar(y) * subrows_per_pixel - .5).ceil().to_primitive();
    return Index(rstd::cmp::min(Scalar(last), rstd::cmp::max(Scalar(first), at)));
}

auto visible_rows(slice<PathEdge> geometry, TileGrid grid) -> Vec<EdgeRows> {
    const auto first = grid.top * subrows_per_tile;
    const auto last = (grid.top + grid.height) * subrows_per_tile;
    Vec<EdgeRows> rows;
    rows.reserve(geometry.len());
    for (usize i {}; i < geometry.len(); ++i) {
        const auto &edge = geometry[i];
        const auto a = sample_boundary(edge.start_y, first, last);
        const auto b = sample_boundary(edge.end_y, first, last);
        if (a != b)
            rows.push({ Index(i.to_primitive()), rstd::cmp::min(a, b), rstd::cmp::max(a, b) });
    }
    rstd::slice_::sort_unstable_by(rows.as_mut_slice().as_mut_ref(),
                                   [](const EdgeRows &a, const EdgeRows &b) {
                                       return a.first < b.first;
                                   });
    return rows;
}

struct ColumnEvent {
    Index column, edge, first_row, last_row;
    int remove_winding {};
    bool enter {};
};

struct TileColumnRange {
    int first, last;
};

auto tile_columns(const PathEdge &edge, Index sample_first, Index sample_last) -> TileColumnRange {
    auto crossing = [&](Index sample) {
        const auto y = (Scalar(sample) + .5) / subrows_per_pixel;
        const auto t = (y - edge.start_y) / (Scalar(edge.end_y) - edge.start_y);
        return Scalar(edge.start_x) * (1 - t) + Scalar(edge.end_x) * t;
    };
    const auto a = crossing(sample_first), b = crossing(sample_last);
    // Account for shader float rounding at the path coordinate limit of 2^22 pixels.
    constexpr Scalar crossing_halo = 4;
    const auto left = rstd::cmp::min(a, b) - crossing_halo;
    const auto right = rstd::cmp::max(a, b) + crossing_halo;
    return { int(f64(left / tile_size).floor().to_primitive()), int(f64(right / tile_size).floor().to_primitive()) };
}

struct Backdrop {
    int deltas[subrows_per_tile + 1] {};
    int winding[subrows_per_tile] {};
    bool scalar {};
    bool uniform_coverage {};
    bool filled {};
    Option<usize> encoded;

    void add(Index start, Index end, int value) {
        deltas[start] += value;
        deltas[end] -= value;
    }

    void summarize(bool even_odd) {
        auto inside = [even_odd](int value) {
            return even_odd ? value % 2 != 0 : value != 0;
        };
        scalar = uniform_coverage = true;
        filled = inside(deltas[0]);
        int count {};
        for (Index i {}; i < subrows_per_tile; ++i) {
            count += deltas[i];
            winding[i] = count;
            scalar &= count == winding[0];
            uniform_coverage &= inside(count) == filled;
        }
        encoded = None();
    }

    auto tile(Words &words, usize edge_list, usize edge_count) -> Result<PathEdge, Error> {
        if (edge_count == usize() && uniform_coverage)
            return Ok(PathEdge { filled ? 1.f : 0.f, 0, 0, 0 });
        if (scalar)
            return Ok(
                PathEdge { 2, float(edge_list.to_primitive()), float(edge_count.to_primitive()), float(winding[0]) });
        if (!encoded) {
            const auto first = rstd_try(words.append(usize(tile_size)));
            for (Index i {}; i < tile_size; ++i) {
                const auto row = i * subrows_per_pixel;
                words[first + usize(i)] = { float(winding[row]), float(winding[row + 1]), float(winding[row + 2]), float(winding[row + 3]) };
            }
            encoded = Some(usize(first));
        }
        return Ok(PathEdge { 3, float(edge_list.to_primitive()), float(edge_count.to_primitive()), float(encoded->to_primitive()) });
    }
};

struct ActiveEdges {
    Vec<Index> active;
    Vec<usize> slots;
    usize first {};
    bool changed {};

    explicit ActiveEdges(usize edge_count) { slots.resize(edge_count, {}); }

    void update(const ColumnEvent &event) {
        const auto id = usize(event.edge);
        if (event.enter) {
            slots[id] = active.len();
            active.push(Index(event.edge));
        } else {
            const auto last_slot = active.len() - usize(1);
            const auto moved = active[last_slot];
            active[slots[id]] = moved;
            slots[usize(moved)] = slots[id];
            active.truncate(last_slot);
        }
        changed = true;
    }

    auto encode(Words &words) -> Result<usize, Error> {
        if (changed) {
            const auto count = (active.len() + usize(3)) / usize(4);
            first = rstd_try(words.append(count));
            auto index = [&](usize i) {
                return i < active.len() ? float(active[i]) : 0.f;
            };
            for (usize i {}; i < count; ++i) {
                const auto at = i * usize(4);
                words[first + i] = { index(at), index(at + usize(1)), index(at + usize(2)), index(at + usize(3)) };
            }
            changed = false;
        }
        return Ok(usize(first));
    }
};

void add_events(Vec<ColumnEvent> &events, Backdrop &backdrop, const EdgeRows &span, const PathEdge &edge, TileGrid grid,
                Index row) {
    const auto base = row * subrows_per_tile;
    const auto first = rstd::cmp::max(span.first, base);
    const auto last = rstd::cmp::min(span.last, base + subrows_per_tile);
    const auto range = tile_columns(edge, first, last - 1);
    const int left = int(grid.left), right = int(grid.left + grid.width);
    const int winding = edge.start_y < edge.end_y ? 1 : -1;
    const int initial = range.first > left ? winding : 0;
    if (initial)
        backdrop.add(first - base, last - base, initial);
    if (range.last < left || range.first >= right)
        return;
    events.push({ Index(rstd::cmp::max(range.first, left)), span.edge, first - base, last - base, initial, true });
    if (range.last + 1 < right)
        events.push({ Index(range.last + 1), span.edge });
}

auto encode_row(Words &words, Vec<ColumnEvent> &events, Backdrop &backdrop, ActiveEdges &local, TileGrid grid,
                Index row, bool even_odd) -> Result<empty, Error> {
    rstd::slice_::sort_unstable_by(events.as_mut_slice().as_mut_ref(),
                                   [](const ColumnEvent &a, const ColumnEvent &b) {
                                       return a.column < b.column;
                                   });
    local.active.clear();
    local.first = {};
    local.changed = false;
    backdrop.summarize(even_odd);
    usize cursor {};
    for (Index column = grid.left; column < grid.left + grid.width; ++column) {
        bool winding_changed {};
        while (cursor < events.len() && events[cursor].column == column) {
            const auto &event = events[cursor++];
            local.update(event);
            if (event.remove_winding) {
                backdrop.add(event.first_row, event.last_row, -event.remove_winding);
                winding_changed = true;
            }
        }
        if (winding_changed)
            backdrop.summarize(even_odd);
        const auto first = rstd_try(local.encode(words));
        const auto tile = usize(1) + usize(row - grid.top) * usize(grid.width) + usize(column - grid.left);
        words[tile] = rstd_try(backdrop.tile(words, first, local.active.len()));
    }
    return Ok(empty {});
}
} // namespace

auto append_path_tiles(Vec<PathEdge> &output, slice<PathEdge> geometry, FrameClipBounds bounds, PixelSize extent,
                       bool even_odd, usize max_words) -> Result<Index, Error> {
    Words words { output, output.len(), max_words };
    TileGrid grid {};
    if (!geometry.is_empty())
        grid.from_bounds(bounds, extent);
    const Serial table_words = 1 + Serial(grid.width) * grid.height;
    const bool empty_grid = grid.width == 0 || grid.height == 0;
    const auto count = table_words + (empty_grid ? 0 : geometry.len().to_primitive());
    (void)rstd_try(words.required(count));
    (void)rstd_try(words.append(usize(table_words)));
    words[usize()] = { float(grid.left), float(grid.top), float(grid.width), float(grid.height) };
    if (!empty_grid) {
        output.extend_from_slice(geometry);
        const auto spans = visible_rows(geometry, grid);
        Vec<EdgeRows> active_rows;
        Vec<ColumnEvent> events;
        ActiveEdges local(geometry.len());
        usize next {};
        for (Index row = grid.top; row < grid.top + grid.height; ++row) {
            const auto first = row * subrows_per_tile;
            active_rows.retain([first](const EdgeRows &span) {
                return span.last > first;
            });
            while (next < spans.len() && spans[next].first < first + subrows_per_tile)
                active_rows.push(EdgeRows(spans[next++]));
            events.clear();
            Backdrop backdrop;
            for (const auto &span : active_rows)
                add_events(events, backdrop, span, geometry[usize(span.edge)], grid, row);
            rstd_try(encode_row(words, events, backdrop, local, grid, row, even_odd));
        }
    }
    words.keep = true;
    return Ok(Index(words.first.to_primitive()));
}
} // namespace vui::gpu::detail
