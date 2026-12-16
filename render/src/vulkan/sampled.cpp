module;
#include <rstd/macro.hpp>
module vui.render;
import :vulkan.sampled;
using namespace rstd::prelude;

namespace vui::gpu::detail {
auto make_sampled(vk::TextureContext &textures, VkExtent2D extent, vrento::TextureFormat format,
                  vrento::texture::TextureMemoryPurpose purpose, Index mip_levels)
    -> Result<rstd::sync::Arc<SampledImage>, Error> {
    const auto &device = textures.session().device();
    auto features = device.gpu().GetFormatProperties(vk::ToVkType(format)).optimalTilingFeatures;
    constexpr auto required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                              VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if ((features & required) != required)
        return Err(Error { Stage::Unsupported });
    vrento::texture::TextureDesc info;
    info.extent = { extent.width, extent.height, 1 };
    info.mip_levels = mip_levels;
    info.format = format;
    info.memory_purpose = purpose;
    auto image = rstd_try(textures.CreateTexture(info),
                          Err(Error::texture(_e.kind == vrento::texture::ErrorKind::Unsupported ? Stage::Unsupported : Stage::Allocation,
                                             rstd::move(_e))));
    auto view = rstd_try(textures.CreateView(image, {}), Err(Error { Stage::Allocation, VkResult(_e.native) }));
    auto allocator = purpose == vrento::texture::TextureMemoryPurpose::Image
                         ? image_allocator(ImageMemoryKind::Control)
                         : memory_allocator(MemoryKind::RenderCache);
    auto binding = rstd_try(rstd::sync::Arc<dyn<vk::GraphBinding>>::try_make_in(
                                allocator.clone(),
                                vk::GraphTextureBinding(view)),
                            Err(Error { Stage::Allocation, VK_ERROR_OUT_OF_HOST_MEMORY }));
    auto sampled = rstd_try(rstd::sync::Arc<SampledImage>::try_make_in(
                                rstd::move(allocator),
                                rstd::move(image),
                                rstd::move(view),
                                rstd::move(binding),
                                extent),
                            Err(Error { Stage::Allocation, VK_ERROR_OUT_OF_HOST_MEMORY }));
    return Ok(rstd::move(sampled));
}

auto make_upload(const SampledImage &image, rstd::bytes::Bytes bytes, Index mip)
    -> vrento::texture::TextureUpload {
    vrento::texture::TextureUpload upload;
    upload.target = image.view;
    upload.mip = mip;
    upload.width = image.extent.width >> mip;
    if (!upload.width)
        upload.width = 1;
    upload.height = image.extent.height >> mip;
    if (!upload.height)
        upload.height = 1;
    upload.bytes = rstd::move(bytes);
    return upload;
}

auto make_upload(const SampledImage &image, slice<unsigned char> pixels, Index mip)
    -> vrento::texture::TextureUpload {
    auto data = slice<u8>::from_raw_parts(reinterpret_cast<const byte *>(pixels.as_raw_ptr()), pixels.len());
    return make_upload(image, rstd::bytes::Bytes::copy_from_slice_in(data, memory_allocator(MemoryKind::RenderFrame)), mip);
}

auto make_image_sampler(vk::TextureContext &textures, const ImageData &image, bool linear)
    -> Result<vrento::texture::SamplerRef, Error> {
    auto options = image.texture_options();
    auto wrap = [](ImageWrap value) {
        return value == ImageWrap::Repeat   ? vrento::TextureWrap::REPEAT
               : value == ImageWrap::Mirror ? vrento::TextureWrap::MIRRORED_REPEAT
                                            : vrento::TextureWrap::CLAMP_TO_EDGE;
    };
    vrento::texture::SamplerDesc desc;
    desc.sample.wrapS = wrap(options.wrap_u);
    desc.sample.wrapT = wrap(options.wrap_v);
    desc.sample.magFilter = desc.sample.minFilter =
        linear ? vrento::TextureFilter::LINEAR : vrento::TextureFilter::NEAREST;
    desc.sample.mipFilter = options.mipmaps == ImageMipmapSampling::None      ? vrento::TextureMipmapFilter::None
                            : options.mipmaps == ImageMipmapSampling::Nearest ? vrento::TextureMipmapFilter::Nearest
                                                                              : vrento::TextureMipmapFilter::Linear;
    desc.max_lod = options.mipmaps == ImageMipmapSampling::None ? 0 : float(image.mip_count() - 1);
    desc.lod_bias = float(options.mip_bias);
    auto limit = textures.session().device().capabilities().max_sampler_anisotropy;
    desc.max_anisotropy = rstd::min(float(options.max_anisotropy), limit);
    return Ok(rstd_try(textures.CreateSampler(desc), Err(Error::texture(Stage::Allocation, rstd::move(_e)))));
}
} // namespace vui::gpu::detail
