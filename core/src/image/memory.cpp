module vui;
import :image.memory;

using namespace rstd::prelude;
using namespace rstd::alloc;

namespace vui {
namespace {
using Root = rstd::sync::Arc<VirtualMemoryAllocator>;
using Pool = SharedPoolAllocator<Root>;

struct Area {
    Pool pool;
    SharedAllocator allocator;

    explicit Area(const Root &root)
        : pool(Pool::try_make_in(root.clone(),
                   { .size_classes = PoolSizeClasses::Fine, .target_blocks_per_slab = usize(32),
                     .slab_granularity = root->page_size() }, root.clone()).unwrap()),
          allocator(SharedAllocator::try_make_in(root.clone(), pool.clone()).unwrap()) {}
};

struct ImageMemory {
    Root root = Root::make_in(VirtualMemoryAllocator {});
    Area areas[unsigned(ImageMemoryKind::Count)] { Area(root), Area(root), Area(root), Area(root), Area(root) };
};

auto memory() -> ImageMemory & {
    static ImageMemory instance;
    return instance;
}
}

auto image_allocator(ImageMemoryKind kind) -> SharedAllocator {
    if (unsigned(kind) >= unsigned(ImageMemoryKind::Count))
        rstd::panic("invalid image memory area");
    return memory().areas[unsigned(kind)].allocator.clone();
}

auto image_memory_stats() -> ImageMemoryStats {
    auto &image = memory();
    ImageMemoryStats result;
    for (unsigned i {}; i < unsigned(ImageMemoryKind::Count); ++i) {
        const auto stats = image.areas[i].pool.statistics();
        result.areas[i] = { stats.live_bytes.to_primitive(), stats.peak_live_bytes.to_primitive(),
                            stats.reserved_bytes.to_primitive(), stats.retained_bytes.to_primitive() };
    }
    const auto stats = image.root->statistics();
    result.mapped_bytes = stats.mapped_bytes.to_primitive();
    result.peak_mapped_bytes = stats.mapped_bytes_peak.to_primitive();
    result.mappings = stats.mappings.to_primitive();
    return result;
}

void trim_image_memory() {
    for (auto &area : memory().areas)
        (void)area.pool.trim();
}
}
