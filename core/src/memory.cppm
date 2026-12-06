export module vui:memory;
import rstd;
import :types;

export namespace vui {
enum class MemoryKind {
    ImageEncoded, ImageDecode, ImagePixels, ImageUpload, ImageControl,
    FramePlan, FramePlanner, Count
};

struct MemoryAreaStats {
    Serial live_bytes {}, peak_bytes {}, reserved_bytes {}, idle_bytes {};
};

struct MemoryStats {
    MemoryAreaStats areas[unsigned(MemoryKind::Count)] {};
    Serial mapped_bytes {}, peak_mapped_bytes {}, mappings {};
};

auto memory_allocator(MemoryKind kind) -> rstd::alloc::SharedAllocator;
auto memory_stats() -> MemoryStats;
void trim_memory(MemoryKind kind);
}
