module vui.render:vulkan.sampled;
import :vulkan.renderer;
using namespace rstd::prelude;
namespace vui::gpu::detail {
namespace vk = ::vrento::vulkan;
struct ImageSampler {
    vrento::texture::SamplerRef lease;
    VkSampler handle;
};
struct SampledImage {
    vrento::texture::TextureRef image;
    vrento::texture::TextureViewRef view;
    rstd::sync::Arc<dyn<vk::GraphBinding>> binding;
    VkExtent2D extent;
    Serial bytes {}, source_bytes {}, upload_bytes {};
    Option<ImageSampler> nearest {}, linear {};
    rstd::sync::atomic::Atomic<bool> upload_counted {};

    SampledImage(vrento::texture::TextureRef image, vrento::texture::TextureViewRef view,
                 rstd::sync::Arc<dyn<vk::GraphBinding>> binding, VkExtent2D extent)
        : image(rstd::move(image)), view(rstd::move(view)), binding(rstd::move(binding)), extent(extent) {}
};
auto make_sampled(vk::TextureContext &textures, VkExtent2D extent, vrento::TextureFormat format,
                  vrento::texture::TextureMemoryPurpose purpose, Index mip_levels = 1)
    -> Result<rstd::sync::Arc<SampledImage>, Error>;
auto make_upload(const SampledImage &image, rstd::bytes::Bytes bytes, Index mip = 0)
    -> vrento::texture::TextureUpload;
auto make_upload(const SampledImage &image, slice<unsigned char> pixels, Index mip = 0)
    -> vrento::texture::TextureUpload;
auto make_image_sampler(vk::TextureContext &textures, const ImageData &image, bool linear)
    -> Result<vrento::texture::SamplerRef, Error>;

} // namespace vui::gpu::detail
