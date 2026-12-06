module;
#include <rstd/macro.hpp>
module vui.render;
import :images;
import licolor;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::gpu::detail {
struct SrgbPremultiplication {
    unsigned char values[256 * 256];
    SrgbPremultiplication() {
        licolor::LinearSrgb decoded[256];
        for (unsigned channel {}; channel < 256; ++channel)
            decoded[channel] = licolor::to_linear(licolor::decode_srgba8({ u8(channel) }).color);
        for (unsigned alpha {}; alpha < 256; ++alpha)
            for (unsigned channel {}; channel < 256; ++channel) {
                const auto encoded = licolor::to_encoded(licolor::LinearSrgb { decoded[channel].r * f64(alpha / 255.0) });
                values[alpha * 256 + channel] = licolor::encode_srgba8({ encoded }).r.to_primitive();
            }
    }
};

auto image_upload_sources(const FramePlan &plan) -> ImageUploadSources {
    ImageUploadSources sources;
    for (Index pass {}; pass < plan.pass_count().to_primitive(); ++pass)
        plan.for_each_draw(pass, [&](const FrameDraw &draw, const FrameDrawPlacement &) -> Result<empty, Error> {
            if (draw.is_Image())
                sources.insert(draw.as_Image().data.id(), &draw.as_Image().data);
            if (draw.is_Effect())
                for (const auto &input : draw.as_Effect().inputs)
                    if (input.source.is_Image())
                        sources.insert(input.source.as_Image().data.id(), &input.source.as_Image().data);
            return Ok(empty {});
        }).unwrap();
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
    auto image = rstd_try(make_sampled(textures, { source.width(), source.height() },
                                       vrento::TextureFormat::RGBA8_SRGB, vrento::texture::TextureMemoryPurpose::Image,
                                       source.mip_count()));
    image->bytes = source.byte_size();
    if (source.texture_options() != ImageTextureOptions {}) {
        auto sampler = [&](bool linear) -> Result<ImageSampler, Error> {
            auto lease = rstd_try(make_image_sampler(textures, source, linear));
            auto handle = rstd_try(vk::native_sampler(lease), Err(Error::texture(Stage::Allocation, rstd::move(_e))));
            return Ok(ImageSampler { rstd::move(lease), handle });
        };
        image->nearest = Some(rstd_try(sampler(false)));
        image->linear = Some(rstd_try(sampler(true)));
        ++stats.sampler_preparations;
    }
    PreparedImage prepared { rstd::move(image), {} };
    for (Index mip {}; mip < source.mip_count(); ++mip) {
        auto pixels = premultiply_srgb(source.mip_level(mip).unwrap().pixels);
        prepared.uploads.push(rstd_try(make_upload(prepared.gpu.clone(), pixels.as_slice(), mip)));
    }
    return Ok(rstd::move(prepared));
}

void ImageRegistry::submitted(Serial id, const rstd::sync::Arc<SampledImage> &image) {
    if (image->upload_counted)
        return;
    image->upload_counted = true;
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

auto premultiply_srgb(slice<unsigned char> pixels) -> Vec<unsigned char> {
    static const SrgbPremultiplication conversion;
    Vec<unsigned char> result;
    result.reserve(pixels.len());
    for (usize i {}; i < pixels.len(); i += usize(4)) {
        auto alpha = unsigned(pixels[i + usize(3)]);
        for (usize c {}; c < usize(3); ++c) {
            result.push(static_cast<unsigned char>(conversion.values[alpha * 256 + pixels[i + c]]));
        }
        result.push(static_cast<unsigned char>(pixels[i + usize(3)]));
    }
    return result;
}
} // namespace vui::gpu::detail
