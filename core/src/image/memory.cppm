export module vui:image.memory;
import rstd;

export namespace vui {
enum class ImageMemoryKind { Encoded,
                             Decode,
                             Pixels,
                             Upload,
                             Control,
                             Count };

auto image_allocator(ImageMemoryKind kind) -> rstd::alloc::SharedAllocator;
void trim_image_memory();
}
