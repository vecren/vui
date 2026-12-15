module vui.render:common.layers;
import :common.memory;
import vui;
import rstd;

using namespace rstd::prelude;

namespace vui::gpu::detail::layers {
using rstd::sync::Arc;

struct Raster {
    SurfaceInfo surface;
    PixelSize extent;
    Index variant {};
    friend auto operator==(const Raster &, const Raster &) -> bool = default;
};

struct Budget {
    Serial bytes { 32 * 1024 * 1024 };
    Index slots { 64 };

    void limit(Serial max_bytes, Index max_slots) {
        bytes = rstd::cmp::min(bytes, max_bytes);
        slots = rstd::cmp::min(slots, max_slots);
    }
    auto fits(Serial cost) const -> bool { return slots && bytes >= cost; }
    void reserve(Serial cost) {
        bytes -= rstd::cmp::min(bytes, cost);
        if (slots)
            --slots;
    }
};

struct Region {
    Index x, y, width, height;
};

template <class Data>
struct ShapeSample {
    Data data;
    FrameClipBounds bounds;
};

template <class Data>
using Shapes = MemoryVector<ShapeSample<Data>>;

template <class Target, class Data>
struct Entry {
    RetainedLayerSource source;
    Raster raster;
    Arc<Target> color;
    Option<Arc<Shapes<Data>>> shapes;

    auto clone() const -> Entry {
        return { source, raster, color.clone(), shapes.clone() };
    }
};

template <class T>
auto find(slice<T> cache, const RetainedLayerSource &source) -> const T * {
    for (const auto &entry : cache)
        if (entry.source.scene == source.scene && entry.source.node == source.node)
            return &entry;
    return nullptr;
}

template <class T>
auto hit(slice<T> cache, const RetainedLayerSource &source, const Raster &raster) -> const T * {
    const auto *entry = find(cache, source);
    return entry && entry->source == source && entry->raster == raster ? entry : nullptr;
}

template <class Data, class Item>
auto capture(slice<Item> items, auto sample) -> Option<Arc<Shapes<Data>>> {
    if (items.len() > usize(4096))
        return None();
    auto shapes = cache_vector<ShapeSample<Data>>();
    shapes.reserve(items.len());
    for (const auto &item : items) {
        auto value = sample(item);
        if (!value)
            return None();
        shapes.push(value.take().unwrap());
    }
    return Some(Arc<Shapes<Data>>::make_in(memory_allocator(MemoryKind::RenderCache), rstd::move(shapes)));
}

// Compare only self-contained draw data. A binding or mask offset cannot identify its pixels.
template <class Target, class Data>
auto damage(const Entry<Target, Data> &old, const Raster &raster, const Option<Arc<Shapes<Data>>> &shapes,
            FrameClipBounds area) -> Option<Region> {
    if (old.raster != raster || !old.shapes || !shapes)
        return None();
    const auto before = (*old.shapes)->as_slice(), after = (*shapes)->as_slice();
    FrameClipBounds changed {};
    const auto add = [&](FrameClipBounds bounds) {
        bounds = bounds.intersect(area);
        if (bounds.empty())
            return;
        changed = changed.empty() ? bounds : FrameClipBounds {
            rstd::cmp::min(changed.left, bounds.left), rstd::cmp::min(changed.top, bounds.top),
            rstd::cmp::max(changed.right, bounds.right), rstd::cmp::max(changed.bottom, bounds.bottom)
        };
    };
    const auto common = rstd::cmp::min(before.len(), after.len());
    for (usize i {}; i < common; ++i) {
        if (!rstd::mem::memcmp(&before[i].data, &after[i].data, usize(sizeof(Data))))
            continue;
        add(before[i].bounds);
        add(after[i].bounds);
    }
    for (usize i = common; i < before.len(); ++i)
        add(before[i].bounds);
    for (usize i = common; i < after.len(); ++i)
        add(after[i].bounds);
    if (changed.empty())
        return None();
    const auto x = f64(changed.left).floor().to_primitive(), y = f64(changed.top).floor().to_primitive();
    const auto right = f64(changed.right).ceil().to_primitive(), bottom = f64(changed.bottom).ceil().to_primitive();
    if (x == area.left && y == area.top && right == area.right && bottom == area.bottom)
        return None();
    return Some(Region { Index(x - area.left), Index(y - area.top), Index(right - x), Index(bottom - y) });
}

void record_update(auto &stats, PixelSize extent, const Option<Region> &damage) {
    ++stats.retained_layer_updates;
    if (damage) {
        ++stats.retained_layer_partial_updates;
        extent = { damage->width, damage->height };
    }
    stats.retained_layer_dirty_pixels += Serial(extent.width) * extent.height;
}
} // namespace vui::gpu::detail::layers
