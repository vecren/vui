module;
#include <rstd/macro.hpp>
module vui.render;
import :vulkan.images;
import vui.image_upload;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::gpu::detail {
auto image_upload_sources(const FramePlan &plan) -> ImageUploadSources {
    auto sources = ImageUploadSources::make_in(image_allocator(ImageMemoryKind::Control));
    for (Index pass {}; pass < plan.pass_count().to_primitive(); ++pass)
        plan.for_each_draw(pass, [&](const FrameDraw &draw, const FrameDrawPlacement &) -> Result<empty, Error> {
                if (draw.is_Image())
                    sources.insert(draw.as_Image().data.id(), &draw.as_Image().data);
                if (draw.is_Effect())
                    for (const auto &input : draw.as_Effect().inputs)
                        if (input.source.is_Image())
                            sources.insert(input.source.as_Image().data.id(), &input.source.as_Image().data);
                return Ok(empty {});
            })
            .unwrap();
    return sources;
}

auto ImageRegistry::reuse(Serial id) -> Option<rstd::sync::Arc<SampledImage>> {
    if (auto found = images_.get(id))
        if (auto image = (**found).upgrade(); image && image->image.ready().valid()) {
            ++stats.hits;
            return Some(rstd::move(image));
        }
    ++stats.misses;
    return None();
}

auto ImageRegistry::upload(vk::TextureContext &textures, const ImageData &source) -> Result<PreparedImage, Error> {
    using Format = vrento::TextureFormat;
    auto allocate = [&](Format format) {
        return make_sampled(textures, { source.width(), source.height() }, format,
                            vrento::texture::TextureMemoryPurpose::Image, source.mip_count());
    };
    auto blocks = source.block_data();
    auto create = [&] {
        if (blocks) {
            auto sampled = allocate(source.format() == ImageFormat::Bc1Srgb ? Format::BC1_SRGB : Format::BC3_SRGB);
            if (sampled || sampled.as_ref().unwrap_err().stage != Stage::Unsupported)
                return sampled;
            blocks = None();
        }
        return allocate(Format::RGBA8_SRGB);
    };
    PreparedImage prepared { rstd_try(create()) };
    auto data = prepared.gpu.get_mut().unwrap();
    data->source_bytes = source.byte_size();
    if (source.texture_options() != ImageTextureOptions {}) {
        auto sampler = [&](bool linear) -> Result<ImageSampler, Error> {
            auto lease = rstd_try(make_image_sampler(textures, source, linear));
            auto handle = rstd_try(vk::native_sampler(lease), Err(Error::texture(Stage::Allocation, rstd::move(_e))));
            return Ok(ImageSampler { rstd::move(lease), handle });
        };
        data->nearest = Some(rstd_try(sampler(false)));
        data->linear = Some(rstd_try(sampler(true)));
        ++stats.sampler_preparations;
    }
    if (blocks) {
        data->bytes = data->source_bytes;
        prepared.uploads.push(make_upload(*data, blocks.take().unwrap()));
    } else {
        for (Index mip {}; mip < source.mip_count(); ++mip) {
            auto level = rstd_try(image_upload::premultiply_srgb(source, mip),
                                  Err(Error { Stage::Allocation, VK_ERROR_OUT_OF_HOST_MEMORY }));
            data->bytes += level.pixels.len().to_primitive();
            prepared.uploads.push(make_upload(*data, rstd::move(level.pixels), mip));
        }
    }
    return Ok(rstd::move(prepared));
}

void ImageRegistry::submitted(Serial id, const rstd::sync::Arc<SampledImage> &image) {
    if (image->upload_counted.exchange(true, rstd::sync::atomic::Ordering::Relaxed))
        return;
    ++stats.uploads;
    stats.uploaded_bytes += image->bytes;
    images_.insert(id, image.downgrade());
}

void ImageRegistry::prune() {
    images_.retain([](Serial, const rstd::sync::Weak<SampledImage> &image) {
        return image.strong_count() != usize(0);
    });
}

auto ImageRegistry::diagnostics() const -> ImageCacheStats {
    auto result = stats;
    for (const auto &weak : images_.values())
        if (auto image = (*weak).upgrade()) {
            ++result.entries;
            result.gpu_bytes += image->bytes;
        }
    return result;
}

void ImageRegistry::clear() {
    images_.clear();
    ++stats.clears;
}

void ImageRetention::sampled(Serial id, const rstd::sync::Arc<SampledImage> &image, bool retain) {
    if (!eligible(image->bytes))
        return;
    if (auto cached = images_.peek(id)) {
        if (rstd::sync::Arc<SampledImage>::ptr_eq(**cached, image))
            (void)images_.touch(id);
        else
            images_.insert(id, image.clone());
    } else if (retain) {
        images_.insert(id, image.clone());
    }
}

void ImageRetention::set_limit(Serial bytes) {
    limit_ = bytes;
    trim();
}

void ImageRetention::diagnose(ImageCacheStats &stats) {
    stats.retention_limit_bytes = limit_;
    stats.evictions = evictions_;
    images_.retain([&](Serial, const rstd::sync::Arc<SampledImage> &image) {
        if (image.strong_count() == usize(1)) {
            stats.retained_bytes += image->bytes;
            ++stats.retained_entries;
        }
        return true;
    });
}

void ImageRetention::trim() {
    if (!limit_) {
        evictions_ += images_.len().to_primitive();
        images_.clear();
        return;
    }
    ImageCacheStats usage;
    diagnose(usage);
    if (usage.retained_bytes <= limit_)
        return;
    images_.retain([&](Serial, const rstd::sync::Arc<SampledImage> &image) {
        if (usage.retained_bytes <= limit_ || image.strong_count() != usize(1))
            return true;
        usage.retained_bytes -= rstd::cmp::min(usage.retained_bytes, image->bytes);
        ++evictions_;
        return false;
    });
}

void ImageRetention::clear() {
    images_.clear();
}

} // namespace vui::gpu::detail
