module vui;
import :memory;

using namespace rstd::prelude;
using namespace rstd::alloc;

namespace vui {
namespace {
using Root = rstd::sync::Arc<VirtualMemoryAllocator>;
using Pool = SharedPoolAllocator<Root>;

struct Area {
    Pool pool;
    SharedAllocator allocator;

    explicit Area(const Root &root, bool frame = false)
        : pool(Pool::try_make_in(root.clone(),
                   { .max_pooled_block_bytes = usize(frame ? 131072 : 65536),
                     .size_classes = PoolSizeClasses::Fine, .target_blocks_per_slab = usize(32),
                     .slab_granularity = root->page_size() }, root.clone()).unwrap()),
          allocator(SharedAllocator::try_make_in(root.clone(), pool.clone()).unwrap()) {}
};

struct Memory {
    Root root = Root::make_in(VirtualMemoryAllocator {});
    Area areas[unsigned(MemoryKind::Count)] {
        Area(root), Area(root), Area(root), Area(root), Area(root), Area(root, true), Area(root, true)
    };
};

auto memory() -> Memory & {
    static Memory instance;
    return instance;
}

auto area(MemoryKind kind) -> Area & {
    if (unsigned(kind) >= unsigned(MemoryKind::Count))
        rstd::panic("invalid memory area");
    return memory().areas[unsigned(kind)];
}
}

auto memory_allocator(MemoryKind kind) -> SharedAllocator {
    return area(kind).allocator.clone();
}

auto memory_stats() -> MemoryStats {
    const auto &owner = memory();
    MemoryStats result;
    for (unsigned i {}; i < unsigned(MemoryKind::Count); ++i) {
        const auto stats = owner.areas[i].pool.statistics();
        result.areas[i] = { stats.live_bytes.to_primitive(), stats.peak_live_bytes.to_primitive(),
                            stats.reserved_bytes.to_primitive(), stats.retained_bytes.to_primitive() };
    }
    const auto stats = owner.root->statistics();
    result.mapped_bytes = stats.mapped_bytes.to_primitive();
    result.peak_mapped_bytes = stats.mapped_bytes_peak.to_primitive();
    result.mappings = stats.mappings.to_primitive();
    return result;
}

void trim_memory(MemoryKind kind) {
    (void)area(kind).pool.trim();
}
}
