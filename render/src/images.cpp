module;
#include <rstd/macro.hpp>
module vui.render;
import :images;
import licolor;
using namespace rstd::prelude;

namespace vui::gpu::detail {
struct SrgbPremultiplication {
    unsigned char values[256 * 256];
    SrgbPremultiplication() {
        licolor::LinearSrgb decoded[256];
        for (unsigned channel{}; channel < 256; ++channel)
            decoded[channel] = licolor::to_linear(licolor::decode_srgba8({u8(channel)}).color);
        for (unsigned alpha{}; alpha < 256; ++alpha)
            for (unsigned channel{}; channel < 256; ++channel) {
                const auto encoded = licolor::to_encoded(licolor::LinearSrgb{decoded[channel].r * f64(alpha / 255.0)});
                values[alpha * 256 + channel] = licolor::encode_srgba8({encoded}).r.to_primitive();
            }
    }
};

auto ImageCache::evict(const ImageEntry &entry) -> Serial {
    const auto bytes = entry.data.byte_size();
    --stats.entries;
    stats.cpu_bytes -= bytes;
    if (entry.gpu.is_some())
        stats.gpu_bytes -= bytes;
    ++stats.evictions;
    return bytes;
}

void ImageCache::reset_visibility() {
    for (auto &entry : entries)
        entry.visible = false;
}

void ImageCache::mark_visible(Index index, const rstd::sync::Arc<SampledImage> &image) {
    if (usize(index) < entries.len()) {
        auto &entry = entries[usize(index)];
        if (entry.gpu && rstd::sync::Arc<SampledImage>::ptr_eq(*entry.gpu, image))
            entry.visible = true;
    }
}

void ImageCache::trim_retained() {
    if (!retained_limit)
        return;
    Serial bytes{};
    for (const auto &entry : entries)
        if (!entry.visible && entry.gpu)
            bytes += entry.data.byte_size();
    if (bytes <= *retained_limit)
        return;
    const auto count = entries.len();
    entries.retain([&](const ImageEntry &entry) {
        if (bytes <= *retained_limit || entry.visible || !entry.gpu)
            return true;
        bytes -= evict(entry);
        return false;
    });
    if (entries.len() != count)
        index_epoch_ = new_session();
}

auto ImageCache::reserve_frame(const FramePlan &plan, Index max_extent) -> Result<empty, Error> {
    if (!limits.evict_unused && retained_limit.is_none())
        return Ok(empty{});
    Vec<ImageData> required;
    Serial bytes{};
    auto collect_image = [&](const FrameDraw &draw, const FrameDrawPlacement &) -> Result<empty, Error> {
        if (!draw.is_Image())
            return Ok(empty{});
        const auto &image = draw.as_Image().data;
        bool known{};
        for (const auto &value : required)
            known |= value.id() == image.id();
        if (known)
            return Ok(empty{});
        if (image.width() > max_extent || image.height() > max_extent)
            return Err(Error{Stage::ImageCacheLimit});
        bytes += image.byte_size();
        required.push(image.without_metadata());
        return Ok(empty{});
    };
    for (Index pass{}; pass < plan.pass_count().to_primitive(); ++pass) {
        auto collected = plan.for_each_draw(pass, collect_image);
        if (collected.is_err())
            return collected;
    }
    if (required.len() > usize(limits.max_entries) || bytes > limits.max_bytes)
        return Err(Error{Stage::ImageCacheLimit});
    Serial added_bytes{};
    Index added_entries{};
    for (const auto &image : required) {
        bool cached{};
        for (const auto &entry : entries)
            cached |= entry.data.id() == image.id();
        if (!cached) {
            added_bytes += image.byte_size();
            ++added_entries;
        }
    }
    auto total_entries = stats.entries + added_entries;
    auto total_bytes = stats.cpu_bytes + added_bytes;
    const auto count = entries.len();
    // Reserve before resolving indices; completed frames retain their GPU bindings.
    entries.retain([&](const ImageEntry &entry) {
        if (total_entries <= limits.max_entries && total_bytes <= limits.max_bytes)
            return true;
        for (const auto &image : required)
            if (image.id() == entry.data.id())
                return true;
        --total_entries;
        total_bytes -= evict(entry);
        return false;
    });
    if (entries.len() != count)
        index_epoch_ = new_session();
    return Ok(empty{});
}

void ImageCache::clear() {
    entries.clear();
    stats.cpu_bytes = stats.gpu_bytes = 0;
    stats.entries = 0;
    ++stats.clears;
    index_epoch_ = new_session();
}

auto ImageCache::resolve(const ImageData &data, Index max_extent) -> Result<Index, Error> {
    for (usize i{}; i < entries.len(); ++i)
        if (entries[i].data.id() == data.id()) {
            ++stats.hits;
            return Ok(static_cast<Index>(i.to_primitive()));
        }
    ++stats.misses;
    auto bytes = data.byte_size();
    if (entries.len() >= usize(limits.max_entries) || data.width() > max_extent || data.height() > max_extent ||
        bytes > limits.max_bytes || stats.cpu_bytes > limits.max_bytes - bytes)
        return Err(Error{Stage::ImageCacheLimit});
    auto index = static_cast<Index>(entries.len().to_primitive());
    entries.push(ImageEntry{data.without_metadata(), {}, false});
    stats.cpu_bytes += bytes;
    stats.entries = index + 1;
    return Ok(index);
}

auto ImageCache::prepare(Index index, vk::TextureContext &textures) -> Result<PreparedImage, Error> {
    auto &entry = entries[usize(index)];
    if (!entry.gpu) {
        auto image = rstd_try(make_sampled(textures, {entry.data.width(), entry.data.height()}, format,
                                          entry.data.mip_count()));
        image->bytes = entry.data.byte_size();
        if (entry.data.texture_options() != ImageTextureOptions{}) {
            auto sampler = [&](bool linear) -> Result<ImageSampler, Error> {
                auto lease = rstd_try(make_image_sampler(textures, entry.data, linear));
                auto handle =
                    rstd_try(vk::native_sampler(lease), Err(Error::texture(Stage::Allocation, rstd::move(_e))));
                return Ok(ImageSampler{rstd::move(lease), handle});
            };
            image->nearest = Some(rstd_try(sampler(false)));
            image->linear = Some(rstd_try(sampler(true)));
            ++stats.sampler_preparations;
        }
        entry.gpu = Some(rstd::move(image));
        stats.gpu_bytes += entry.data.byte_size();
    }
    PreparedImage prepared{entry.gpu->clone(), {}};
    if (!entry.resident) {
        for (Index mip{}; mip < entry.data.mip_count(); ++mip) {
            auto pixels = premultiply_srgb(entry.data.mip_level(mip).unwrap().pixels);
            prepared.uploads.push(rstd_try(make_upload(prepared.gpu.clone(), pixels.as_slice(), mip)));
        }
    }
    return Ok(rstd::move(prepared));
}

auto premultiply_srgb(slice<unsigned char> pixels) -> Vec<unsigned char> {
    static const SrgbPremultiplication conversion;
    Vec<unsigned char> result;
    result.reserve(pixels.len());
    for (usize i{}; i < pixels.len(); i += usize(4)) {
        auto alpha = unsigned(pixels[i + usize(3)]);
        for (usize c{}; c < usize(3); ++c) {
            result.push(static_cast<unsigned char>(conversion.values[alpha * 256 + pixels[i + c]]));
        }
        result.push(static_cast<unsigned char>(pixels[i + usize(3)]));
    }
    return result;
}
} // namespace vui::gpu::detail
