module vui;
import :memory;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace rstd::alloc;

namespace vui {
namespace {
using AreaTracker = SharedTrackingAllocator<SharedPoolAllocator>;

#if !(defined(__wasm32__) && __is_target_os(unknown))
auto memory_heap_slot() -> const rstd::sync::OnceLock<SharedHeap> & {
    static const rstd::sync::OnceLock<SharedHeap> heap;
    return heap;
}
#endif

struct PoolBinding {
    MemoryKind owner;
    Option<ref<str>> shared_name;
};

auto pool_binding(MemoryKind kind) -> PoolBinding {
    switch (kind) {
    case MemoryKind::Document:
    case MemoryKind::Composition:
        return { MemoryKind::Document, Some("document_composition"_str) };
    case MemoryKind::Scene:
    case MemoryKind::DisplayList:
        return { MemoryKind::Scene, Some("scene_display_list"_str) };
    default:
        return { kind, None() };
    }
}

auto pool_options(MemoryKind kind, usize page_size) -> PoolOptions {
    PoolOptions options {
        .retained_bytes = usize(),
        .size_classes = PoolSizeClasses::Fine,
        .target_blocks_per_slab = usize(32),
        .slab_granularity = page_size
    };
#if !(defined(__wasm32__) && __is_target_os(unknown))
    static const bool compact_slabs = [] {
        const auto value = rstd::env::var("VUI_MEMORY_COMPACT_SLABS"_str);
        return value.is_err() || value->as_str() != "0"_str;
    }();
    static const bool prefer_fuller_slabs =
        rstd::env::var("VUI_MEMORY_DENSE_SLABS"_str).is_ok_and([](const auto &value) {
            return value.as_str() == "1"_str;
        });
#else
    constexpr bool compact_slabs = true;
    constexpr bool prefer_fuller_slabs = false;
#endif
    if (compact_slabs) {
        options.min_slab_bytes = page_size;
        options.target_blocks_per_slab = usize(16);
        options.initial_blocks_per_slab = usize(2);
        options.slab_bytes = (usize(96 * 1024) / page_size).max(usize(1)) * page_size;
    }
    if (prefer_fuller_slabs)
        options.slab_selection = PoolSlabSelection::PreferFuller;
    switch (kind) {
    case MemoryKind::FramePlan:
    case MemoryKind::FramePlanner:
    case MemoryKind::Document:
    case MemoryKind::Scene:
    case MemoryKind::RenderFrame:
    case MemoryKind::RenderCache:
    case MemoryKind::Text:
    case MemoryKind::CpuRaster:
        options.max_pooled_block_bytes = usize(128 * 1024);
        break;
    default:
        break;
    }
    return options;
}

struct Area {
    SharedAllocator allocator;
    Option<AreaTracker::Observer> tracker;
};

struct Memory {
    rstd::sync::OnceLock<SharedPoolAllocator> pools[unsigned(MemoryKind::Count)];
    rstd::sync::OnceLock<Area> areas[unsigned(MemoryKind::Count)];

    auto create_area(MemoryKind kind) const -> Area {
        const auto binding = pool_binding(kind);
#if defined(__wasm32__) && __is_target_os(unknown)
        constexpr usize granularity(4096);
        auto upstream = [] {
            return ::alloc::Global {};
        };
#else
        const auto heap = try_memory_heap().unwrap();
        const auto granularity = heap.page_size();
        auto upstream = [&] {
            return heap.allocator();
        };
#endif
        const auto pool = pools[unsigned(binding.owner)].get_or_init([&] {
            return SharedPoolAllocator::try_make_in(
                       upstream(),
                       pool_options(binding.owner, granularity),
                       upstream())
                .unwrap();
        });
        if (binding.shared_name) {
            auto tracker = AreaTracker::try_make_in(upstream(), pool->clone()).unwrap();
            auto observer = tracker.downgrade();
            auto allocator = SharedAllocator::try_make_in(upstream(), rstd::move(tracker)).unwrap();
            return { rstd::move(allocator), Some(rstd::move(observer)) };
        }
        return { SharedAllocator::try_make_in(upstream(), pool->clone()).unwrap(), None() };
    }
};

auto memory() -> Memory & {
#if defined(__wasm32__) && __is_target_os(unknown)
    [[clang::no_destroy]]
#endif
    static Memory instance;
    return instance;
}

void validate_memory_kind(MemoryKind kind) {
    if (unsigned(kind) >= unsigned(MemoryKind::Count))
        rstd::panic("invalid memory area");
}
}

auto memory_kind_name(MemoryKind kind) -> ref<str> {
    constexpr ref<str> names[] {
        "image_encoded"_str,
        "image_decode"_str,
        "image_pixels"_str,
        "image_upload"_str,
        "image_control"_str,
        "frame_plan"_str,
        "frame_planner"_str,
        "document"_str,
        "scene"_str,
        "display_list"_str,
        "composition"_str,
        "render_frame"_str,
        "render_cache"_str,
        "text"_str,
        "host"_str,
        "cpu_raster"_str,
        "localization"_str,
        "vulkan_host"_str
    };
    static_assert(sizeof(names) / sizeof(names[0]) == unsigned(MemoryKind::Count));
    validate_memory_kind(kind);
    return names[unsigned(kind)];
}

auto memory_pool_name(MemoryKind kind) -> ref<str> {
    const auto binding = pool_binding(kind);
    if (binding.shared_name)
        return *binding.shared_name;
    return memory_kind_name(binding.owner);
}

#if !(defined(__wasm32__) && __is_target_os(unknown))
auto try_memory_heap() -> Result<SharedHeap, AllocError> {
    const auto &slot = memory_heap_slot();
    if (const auto existing = slot.get())
        return Ok((*existing)->clone());
    auto heap = SharedHeap::try_make({ .mapping_selection = PageMappingSelection::LongestFreeRange });
    if (heap.is_ok())
        (void)slot.set(heap.unwrap_unchecked());
    if (const auto existing = slot.get())
        return Ok((*existing)->clone());
    return Err(AllocError {});
}

#endif
auto memory_allocator(MemoryKind kind) -> SharedAllocator {
    validate_memory_kind(kind);
    const auto &owner = memory();
    const auto area = owner.areas[unsigned(kind)].get_or_init([&] {
        return owner.create_area(kind);
    });
    return area->allocator.clone();
}

auto memory_stats() -> MemoryStats {
    const auto &owner = memory();
    MemoryStats result;
    for (unsigned i {}; i < unsigned(MemoryKind::Count); ++i) {
        const auto area = owner.areas[i].get();
        if (!area)
            continue;
        const auto pool_kind = pool_binding(MemoryKind(i)).owner;
        auto &pool = result.pools[unsigned(pool_kind)];
        if (!pool.initialized) {
            pool.usage = owner.pools[unsigned(pool_kind)].get().unwrap()->statistics();
            pool.initialized = true;
            result.pool_free_bytes += pool.usage.free_bytes().to_primitive();
        }

        auto &stats = result.areas[i];
        stats.pool = pool_kind;
        stats.initialized = true;
        if (const auto &tracker = (*area)->tracker) {
            const auto tracked = tracker->snapshot().unwrap();
            stats.live_bytes = tracked.live_bytes.to_primitive();
            stats.peak_bytes = tracked.peak_live_bytes.to_primitive();
            stats.allocations = tracked.allocations.to_primitive();
            stats.deallocations = Some(Serial(tracked.deallocations.to_primitive()));
        } else {
            stats.live_bytes = pool.usage.live_bytes.to_primitive();
            stats.peak_bytes = pool.usage.peak_live_bytes.to_primitive();
            stats.allocations = pool.usage.allocations.to_primitive();
        }
    }
#if !(defined(__wasm32__) && __is_target_os(unknown))
    if (const auto heap = memory_heap_slot().get()) {
        const auto stats = (*heap)->statistics();
        result.mapped_bytes = stats.mapped_bytes.to_primitive();
        result.peak_mapped_bytes = stats.peak_mapped_bytes.to_primitive();
        result.mappings = stats.mappings.to_primitive();
        result.mapping_allocations = stats.mapping_allocations.to_primitive();
        result.heap_reserved_bytes = stats.reserved_bytes.to_primitive();
        result.heap_retained_bytes = stats.retained_bytes.to_primitive();
        result.heap_free_bytes = stats.free_bytes.to_primitive();
        result.heap_discarded_free_bytes = stats.discarded_free_bytes.to_primitive();
        result.heap_metadata_bytes = stats.metadata_bytes.to_primitive();
    }
#endif
    return result;
}

auto memory_pool_snapshot(MemoryKind kind) -> Option<PoolSnapshot> {
    validate_memory_kind(kind);
    const auto pool_kind = pool_binding(kind).owner;
    return memory().pools[unsigned(pool_kind)].get().map([](auto pool) {
        return pool->snapshot();
    });
}

#if !(defined(__wasm32__) && __is_target_os(unknown))
auto memory_heap_snapshot() -> Option<PageAllocatorSnapshot> {
    return memory_heap_slot().get().map([](auto heap) {
        return heap->snapshot();
    });
}

#endif
void trim_memory(MemoryKind kind) {
    validate_memory_kind(kind);
    const auto pool_kind = pool_binding(kind).owner;
    if (const auto pool = memory().pools[unsigned(pool_kind)].get()) {
        (void)(*pool)->trim();
#if !(defined(__wasm32__) && __is_target_os(unknown))
        if (const auto heap = memory_heap_slot().get())
            (void)(*heap)->trim();
#endif
    }
}
}
