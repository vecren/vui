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

void ImageRegistry::activate(Serial id, Entry &entry) {
    if (entry.idle) {
        stats_.retained_bytes -= entry.bytes;
        entry.idle = false;
        active_.push(Serial(id));
    }
}

auto ImageRegistry::reuse(Serial id) -> Option<rstd::sync::Arc<SampledImage>> {
    // Preparing a frame pins its images but only an accepted draw refreshes the LRU.
    if (auto found = images_.peek_mut(id))
        if (auto image = (**found).image.upgrade(); image && image->image.ready().valid()) {
            activate(id, **found);
            ++stats_.hits;
            return Some(rstd::move(image));
        }
    ++stats_.misses;
    return None();
}

auto ImageRegistry::update(const ImageData &source) -> Option<PreparedImage> {
    const auto update = source.region_update();
    if (!update.previous)
        return None();
    {
        auto found = images_.peek(update.previous);
        if (!found || !(**found).idle || !(**found).retained)
            return None();
        const auto &gpu = *(**found).retained;
        if (gpu.strong_count() != usize(1) || gpu.weak_count() != usize(1) ||
            gpu->binding.strong_count() != usize(1) || !gpu->image.ready().valid())
            return None();
    }
    auto level = image_upload::premultiply_srgb(source, 0, Some(ImageRegionUpdate(update)));
    if (!level)
        return None();
    // A queued external draw may still hold a weak reference. Reuse only after
    // dropping the registry's own weak reference and proving exclusive access.
    PreparedImage prepared { [&] {
        auto entry = images_.remove(update.previous).unwrap();
        stats_.gpu_bytes -= entry.bytes;
        stats_.retained_bytes -= entry.bytes;
        return entry.retained.take().unwrap();
    }() };
    auto data = prepared.gpu.get_mut();
    if (!data)
        return None();
    auto &gpu = **data;
    gpu.upload_counted.store(false, rstd::sync::atomic::Ordering::Relaxed);
    gpu.upload_bytes = level->pixels.len().to_primitive();
    vrento::texture::TextureUpload upload;
    upload.target = gpu.view;
    upload.x = update.x;
    upload.y = update.y;
    upload.width = level->width;
    upload.height = level->height;
    upload.bytes = rstd::move(level->pixels);
    prepared.uploads.push(rstd::move(upload));
    return Some(rstd::move(prepared));
}

auto ImageRegistry::upload(vk::TextureContext &textures, const ImageData &source) -> Result<PreparedImage, Error> {
    using Format = vrento::TextureFormat;
    auto allocate = [&](Format format) {
        return make_sampled(textures, { source.width(), source.height() }, format, vrento::texture::TextureMemoryPurpose::Image, source.mip_count());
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
        ++stats_.sampler_preparations;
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
    data->upload_bytes = data->bytes;
    return Ok(rstd::move(prepared));
}

void ImageRegistry::submitted(Serial id, const rstd::sync::Arc<SampledImage> &image) {
    if (image->upload_counted.exchange(true, rstd::sync::atomic::Ordering::Relaxed))
        return;
    ++stats_.uploads;
    stats_.uploaded_bytes += image->upload_bytes;
    stats_.gpu_bytes += image->bytes;
    Entry entry { image.downgrade(), image->bytes };
    if (auto found = images_.peek_mut(id)) {
        auto &previous = **found;
        activate(id, previous);
        stats_.gpu_bytes -= previous.bytes;
        previous = rstd::move(entry);
    } else {
        images_.insert(id, rstd::move(entry));
        active_.push(Serial(id));
    }
}

void ImageRegistry::sampled(Serial id, const rstd::sync::Arc<SampledImage> &image, bool retain) {
    if (!eligible(image->bytes))
        return;
    auto found = images_.peek_mut(id);
    if (!found)
        return;
    auto &entry = **found;
    // Two external recordings can upload the same id before either is submitted.
    if (entry.image.as_ptr() != image.as_ptr() || (!entry.retained && !retain))
        return;
    if (!entry.retained)
        entry.retained = Some(image.clone());
    (void)images_.touch(id);
}

void ImageRegistry::trim() {
    // An idle image can only become active through reuse. External submissions
    // may release their last frame reference without a renderer callback.
    active_.retain([&](Serial id) {
        auto &entry = **images_.peek_mut(id);
        const auto owners = entry.image.strong_count();
        if (owners == usize()) {
            stats_.gpu_bytes -= entry.bytes;
            (void)images_.remove(id);
            return false;
        }
        if (!entry.retained || owners != usize(1))
            return true;
        entry.idle = true;
        stats_.retained_bytes += entry.bytes;
        return false;
    });
    if (stats_.retained_bytes <= stats_.retention_limit_bytes)
        return;
    images_.retain([&](Serial, const Entry &entry) {
        if (!entry.idle || stats_.retained_bytes <= stats_.retention_limit_bytes)
            return true;
        stats_.retained_bytes -= entry.bytes;
        stats_.gpu_bytes -= entry.bytes;
        ++stats_.evictions;
        return false;
    });
}

auto ImageRegistry::diagnostics() const -> ImageCacheStats {
    auto result = stats_;
    result.entries = Index(images_.len().to_primitive());
    result.retained_entries = Index((images_.len() - active_.len()).to_primitive());
    return result;
}

void ImageRegistry::drop_retention(bool evict) {
    for (auto id : active_) {
        auto &entry = **images_.peek_mut(id);
        if (evict && entry.retained)
            ++stats_.evictions;
        entry.retained = None();
    }
    if (evict)
        stats_.evictions += (images_.len() - active_.len()).to_primitive();
    stats_.gpu_bytes -= stats_.retained_bytes;
    stats_.retained_bytes = 0;
    images_.retain([](Serial, const Entry &entry) {
        return !entry.idle;
    });
}

void ImageRegistry::set_limit(Serial bytes) {
    stats_.retention_limit_bytes = bytes;
    if (!bytes)
        drop_retention(true);
    trim();
}

void ImageRegistry::clear_retention() {
    drop_retention(false);
    trim();
    ++stats_.clears;
}

void ImageRegistry::clear() {
    active_.clear();
    images_.clear();
    stats_.gpu_bytes = 0;
    stats_.retained_bytes = 0;
    ++stats_.clears;
}

} // namespace vui::gpu::detail
