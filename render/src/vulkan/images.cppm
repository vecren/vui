module vui.render:vulkan.images;
import :vulkan.renderer;
import :vulkan.sampled;
using namespace rstd::prelude;
namespace vui::gpu::detail {
template <class K, class V>
using ImageMap = rstd::collections::HashMap<K, V, rstd::hash::RandomState,
                                            ::alloc::collections::DefaultHashEqual<K>, rstd::alloc::SharedAllocator>;
template <class T>
using ImageVector = Vec<T, rstd::alloc::SharedAllocator>;
using ImageUploadSources = ImageMap<Serial, const ImageData *>;
struct PreparedImage {
    rstd::sync::Arc<SampledImage> gpu;
    ImageVector<vrento::texture::TextureUpload> uploads { image_allocator(ImageMemoryKind::Control) };
};
struct ImageRegistry {
    auto reuse(Serial id) -> Option<rstd::sync::Arc<SampledImage>>;
    auto update(const ImageData &source) -> Option<PreparedImage>;
    auto upload(vk::TextureContext &textures, const ImageData &source) -> Result<PreparedImage, Error>;
    void submitted(Serial id, const rstd::sync::Arc<SampledImage> &image);
    void sampled(Serial id, const rstd::sync::Arc<SampledImage> &image, bool retain);
    auto eligible(Serial bytes) const -> bool { return stats_.retention_limit_bytes && bytes <= stats_.retention_limit_bytes; }
    void set_limit(Serial bytes);
    void trim();
    auto diagnostics() const -> ImageCacheStats;
    void clear_retention();
    void clear();

  private:
    struct Entry {
        rstd::sync::Weak<SampledImage> image;
        Serial bytes;
        Option<rstd::sync::Arc<SampledImage>> retained;
        bool idle {};
    };
    void activate(Serial id, Entry &entry);
    void drop_retention(bool evict);
    ImageCacheStats stats_;
    rstd::collections::LruMap<Serial, Entry, rstd::hash::RandomState,
                              ::alloc::collections::DefaultHashEqual<Serial>, rstd::alloc::SharedAllocator>
        images_ { {}, {}, image_allocator(ImageMemoryKind::Control) };
    ImageVector<Serial> active_ { image_allocator(ImageMemoryKind::Control) };
};

auto image_upload_sources(const FramePlan &plan) -> ImageUploadSources;

} // namespace vui::gpu::detail
