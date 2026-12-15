export module vui:memory;
import rstd;
import :types;

export namespace vui {
enum class MemoryKind {
    ImageEncoded,
    ImageDecode,
    ImagePixels,
    ImageUpload,
    ImageControl,
    FramePlan,
    FramePlanner,
    Document,
    Scene,
    DisplayList,
    Composition,
    RenderFrame,
    RenderCache,
    Text,
    Host,
    CpuRaster,
    Localization,
    VulkanHost,
    Count
};

template <class T>
using MemoryVector = ::alloc::vec::Vec<T, rstd::alloc::SharedAllocator>;

struct MemoryAreaStats {
    Serial live_bytes {}, peak_bytes {}, allocations {};
    rstd::Option<Serial> deallocations;
    MemoryKind pool { MemoryKind::Count };
    bool initialized {};
};

struct MemoryPoolStats {
    rstd::alloc::PoolStatistics usage;
    bool initialized {};
};

struct MemoryStats {
    MemoryAreaStats areas[unsigned(MemoryKind::Count)] {};
    // Indexed by the physical pool identified in each initialized area.
    MemoryPoolStats pools[unsigned(MemoryKind::Count)] {};
    // Mapping statistics cover the shared heap, including any application pools using it.
    Serial mapped_bytes {}, peak_mapped_bytes {}, mappings {}, mapping_allocations {};
    Serial heap_reserved_bytes {}, heap_retained_bytes {}, heap_free_bytes {}, heap_discarded_free_bytes {};
    Serial heap_metadata_bytes {};
    // Reserved space in Vui pools outside live blocks.
    Serial pool_free_bytes {};
};

auto memory_kind_name(MemoryKind kind) -> rstd::ref<rstd::str>;
auto memory_pool_name(MemoryKind kind) -> rstd::ref<rstd::str>;
#if !(defined(__wasm32__) && __is_target_os(unknown))
/// Returns an owning handle to the process-wide heap used by Vui's memory pools.
auto try_memory_heap() -> rstd::Result<rstd::alloc::SharedHeap, rstd::alloc::AllocError>;
#endif
auto memory_allocator(MemoryKind kind) -> rstd::alloc::SharedAllocator;
auto memory_stats() -> MemoryStats;
auto memory_pool_snapshot(MemoryKind kind) -> rstd::Option<rstd::alloc::PoolSnapshot>;
#if !(defined(__wasm32__) && __is_target_os(unknown))
auto memory_heap_snapshot() -> rstd::Option<rstd::alloc::PageAllocatorSnapshot>;
#endif
void trim_memory(MemoryKind kind);
}
