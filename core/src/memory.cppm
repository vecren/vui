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

using vecdraw::MemoryVector;
using vecdraw::MemoryPoolStats;
using MemoryAreaStats = vecdraw::PoolStatistics<MemoryKind>::Area;
struct MemoryStats : vecdraw::HeapStats, vecdraw::PoolStatistics<MemoryKind> {};

auto memory_kind_name(MemoryKind kind) -> rstd::ref<rstd::str>;
auto memory_pool_name(MemoryKind kind) -> rstd::ref<rstd::str>;
#if !(defined(__wasm32__) && __is_target_os(unknown))
using vecdraw::try_memory_heap;
#endif
auto memory_allocator(MemoryKind kind) -> rstd::alloc::SharedAllocator;
auto memory_stats() -> MemoryStats;
auto memory_pool_snapshot(MemoryKind kind) -> rstd::Option<rstd::alloc::PoolSnapshot>;
#if !(defined(__wasm32__) && __is_target_os(unknown))
using vecdraw::memory_heap_snapshot;
#endif
void trim_memory(MemoryKind kind);
}
