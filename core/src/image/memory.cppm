export module vui:image.memory;
import rstd;
import :types;

export namespace vui {
enum class ImageMemoryKind { Encoded, Decode, Pixels, Upload, Control, Count };

struct ImageMemoryArea {
    Serial live_bytes {}, peak_bytes {}, reserved_bytes {}, idle_bytes {};
};

struct ImageMemoryStats {
    ImageMemoryArea areas[unsigned(ImageMemoryKind::Count)] {};
    Serial mapped_bytes {}, peak_mapped_bytes {}, mappings {};
};

auto image_allocator(ImageMemoryKind kind) -> rstd::alloc::SharedAllocator;
auto image_memory_stats() -> ImageMemoryStats;
void trim_image_memory();
}
