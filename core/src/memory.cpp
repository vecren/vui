module vui;
import :memory;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace rstd::alloc;

namespace vui {
namespace {
using Root = rstd::sync::Arc<VirtualMemoryAllocator>;

auto pool_options(MemoryKind kind, usize page_size) -> PoolOptions {
    PoolOptions options {
        .size_classes = PoolSizeClasses::Fine,
        .target_blocks_per_slab = usize(32),
        .slab_granularity = page_size
    };
    switch (kind) {
    case MemoryKind::FramePlan:
    case MemoryKind::FramePlanner:
    case MemoryKind::Document:
    case MemoryKind::Scene:
    case MemoryKind::DisplayList:
    case MemoryKind::Composition:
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
    SharedPoolAllocator pool;
    SharedAllocator allocator;

    explicit Area(const Root &root, MemoryKind kind)
        : pool(SharedPoolAllocator::try_make_in(
                   root.clone(), pool_options(kind, root->page_size()), root.clone())
                   .unwrap()),
          allocator(SharedAllocator::try_make_in(root.clone(), pool.clone()).unwrap()) {}
};

struct Memory {
    Root root = Root::make_in(VirtualMemoryAllocator {});
    rstd::sync::OnceLock<Area> areas[unsigned(MemoryKind::Count)];
};

auto memory() -> Memory & {
    static Memory instance;
    return instance;
}

auto slot(MemoryKind kind) -> const rstd::sync::OnceLock<Area> & {
    if (unsigned(kind) >= unsigned(MemoryKind::Count))
        rstd::panic("invalid memory area");
    return memory().areas[unsigned(kind)];
}
}

auto memory_kind_name(MemoryKind kind) -> ref<str> {
    constexpr ref<str> names[] {
        "image_encoded"_str, "image_decode"_str, "image_pixels"_str, "image_upload"_str,
        "image_control"_str, "frame_plan"_str, "frame_planner"_str, "document"_str, "scene"_str,
        "display_list"_str, "composition"_str, "render_frame"_str, "render_cache"_str, "text"_str,
        "host"_str, "cpu_raster"_str, "localization"_str, "vulkan_host"_str
    };
    static_assert(sizeof(names) / sizeof(names[0]) == unsigned(MemoryKind::Count));
    if (unsigned(kind) >= unsigned(MemoryKind::Count))
        rstd::panic("invalid memory area");
    return names[unsigned(kind)];
}

auto memory_allocator(MemoryKind kind) -> SharedAllocator {
    const auto area = slot(kind).get_or_init([kind] { return Area(memory().root, kind); });
    return area->allocator.clone();
}

auto memory_stats() -> MemoryStats {
    const auto &owner = memory();
    MemoryStats result;
    for (unsigned i {}; i < unsigned(MemoryKind::Count); ++i) {
        const auto area = owner.areas[i].get();
        if (!area)
            continue;
        const auto stats = (*area)->pool.statistics();
        result.areas[i] = {
            .live_bytes = stats.live_bytes.to_primitive(),
            .peak_bytes = stats.peak_live_bytes.to_primitive(),
            .reserved_bytes = stats.reserved_bytes.to_primitive(),
            .idle_bytes = stats.retained_bytes.to_primitive(),
            .allocations = stats.allocations.to_primitive(),
            .reuses = stats.reuses.to_primitive(),
            .live_block_bytes = stats.live_block_bytes.to_primitive(),
            .metadata_bytes = stats.metadata_bytes.to_primitive(),
            .slabs = stats.slabs.to_primitive(),
            .cached_block_bytes = stats.cached_block_bytes.to_primitive(),
            .initialized = true
        };
        result.pool_free_bytes += stats.reserved_bytes.saturating_sub(stats.live_block_bytes).to_primitive();
    }
    const auto stats = owner.root->statistics();
    result.mapped_bytes = stats.mapped_bytes.to_primitive();
    result.peak_mapped_bytes = stats.mapped_bytes_peak.to_primitive();
    result.mappings = stats.mappings.to_primitive();
    result.mapping_allocations = stats.allocation_calls.to_primitive();
    return result;
}

void trim_memory(MemoryKind kind) {
    if (const auto area = slot(kind).get())
        (void)(*area)->pool.trim();
}
}
