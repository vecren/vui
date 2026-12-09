export module vui:memory;
import rstd;
import :types;

export namespace vui {
enum class MemoryKind {
    ImageEncoded, ImageDecode, ImagePixels, ImageUpload, ImageControl,
    FramePlan, FramePlanner,
    Document, Scene, DisplayList, Composition, RenderFrame, RenderCache, Text, Host, CpuRaster, Localization,
    VulkanHost,
    Count
};

template <class T>
using MemoryVector = ::alloc::vec::Vec<T, rstd::alloc::SharedAllocator>;

struct MemoryAreaStats {
    Serial live_bytes {}, peak_bytes {}, reserved_bytes {}, idle_bytes {};
    Serial allocations {}, reuses {};
    Serial live_block_bytes {}, metadata_bytes {}, slabs {}, cached_block_bytes {};
    bool initialized {};
};

struct MemoryStats {
    MemoryAreaStats areas[unsigned(MemoryKind::Count)] {};
    Serial mapped_bytes {}, peak_mapped_bytes {}, mappings {}, mapping_allocations {};
    // Reserved pool space outside live blocks.
    Serial pool_free_bytes {};
};

auto memory_kind_name(MemoryKind kind) -> rstd::ref<rstd::str>;
auto memory_allocator(MemoryKind kind) -> rstd::alloc::SharedAllocator;
auto memory_stats() -> MemoryStats;
void trim_memory(MemoryKind kind);
}
