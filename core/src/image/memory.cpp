module vui;
import :image.memory;
import :memory;

namespace vui {
namespace {
constexpr MemoryKind kinds[] {
    MemoryKind::ImageEncoded, MemoryKind::ImageDecode, MemoryKind::ImagePixels,
    MemoryKind::ImageUpload, MemoryKind::ImageControl
};
static_assert(sizeof(kinds) / sizeof(*kinds) == unsigned(ImageMemoryKind::Count));
}

auto image_allocator(ImageMemoryKind kind) -> rstd::alloc::SharedAllocator {
    if (unsigned(kind) >= unsigned(ImageMemoryKind::Count))
        rstd::panic("invalid image memory area");
    return memory_allocator(kinds[unsigned(kind)]);
}

void trim_image_memory() {
    for (auto kind : kinds)
        trim_memory(kind);
}
}
