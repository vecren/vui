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

// Image IDs are locally issued serials. Mix them without hashing their byte representation.
static constexpr auto image_id_hash(Serial id) noexcept -> u64 {
    return u64(id * 0x9e3779b97f4a7c15ULL);
}

template <class F>
auto for_each_image_source(const FramePlan &plan, F &&visit, Vec<ImageResidentRef> *residents = nullptr)
    -> Result<empty, Error> {
    for (Index pass {}; pass < plan.pass_count().to_primitive(); ++pass) {
        rstd_try(plan.for_each_draw(pass, [&](const FrameDraw &draw, const FrameDrawPlacement &) -> Result<empty, Error> {
            if (draw.is_Image())
                return visit(draw.as_Image().data);
            if (residents && draw.is_ResidentImage())
                residents->push(ImageResidentRef(draw.as_ResidentImage().image));
            if (draw.is_Effect())
                for (const auto &input : draw.as_Effect().inputs)
                    if (input.source.is_Image())
                        rstd_try(visit(input.source.as_Image().data));
            return Ok(empty {});
        }));
    }
    return Ok(empty {});
}

auto ImageCache::cached_index(Serial id) const -> Option<Index> {
    if (auto cached = indices_.find(image_id_hash(id), [id](const IndexedImage &entry) {
            return entry.id == id;
        }))
        return Some(Index((**cached).index));
    return None();
}

auto ImageCache::index_entry(Serial id) -> decltype(indices_)::Entry {
    return indices_.entry(image_id_hash(id), [id](const IndexedImage &entry) {
        return entry.id == id;
    },
                          [](const IndexedImage &entry) {
                              return image_id_hash(entry.id);
                          });
}

auto ImageCache::demanded(Serial id) const -> bool {
    return frame_demand_.find(image_id_hash(id), [id](Serial seen) {
                            return seen == id;
                        })
        .is_some();
}

auto ImageCache::reserve_image(Serial id, Serial bytes) -> Result<empty, Error> {
    auto demand = frame_demand_.entry(image_id_hash(id), [id](Serial seen) {
        return seen == id;
    },
                                      image_id_hash);
    if (demand.is_Occupied())
        return Ok(empty {});
    if (frame_demand_.len() >= usize(limits.max_entries))
        return Err(Error::limit_exceeded(Stage::ImageCacheLimit, "frame_image_entries"_str, frame_demand_.len() + usize(1), limits.max_entries));
    if (bytes > limits.max_bytes - frame_demand_bytes_)
        return Err(Error::limit_exceeded(Stage::ImageCacheLimit, "frame_image_bytes"_str, frame_demand_bytes_ + bytes, limits.max_bytes));
    frame_demand_bytes_ += bytes;
    rstd::move(demand.as_Vacant().value).insert(id);
    return Ok(empty {});
}

void ImageCache::finish_compaction(usize previous_count) {
    if (entries.len() == previous_count)
        return;
    indices_.clear();
    for (Index index {}; usize(index) < entries.len(); ++index) {
        const auto id = entries[usize(index)].id;
        auto entry = index_entry(id);
        rstd::move(entry.as_Vacant().value).insert({ id, index });
    }
    index_epoch_ = new_session();
}

auto ImageCache::evict(const ImageEntry &entry) -> Serial {
    const auto bytes = entry.bytes;
    --stats.entries;
    indexed_bytes_ -= bytes;
    if (entry.gpu.is_some())
        stats.gpu_bytes -= bytes;
    ++stats.evictions;
    return bytes;
}

void ImageCache::reset_visibility() {
    ++visibility_;
}

void ImageCache::mark_visible(Index index, const rstd::sync::Arc<SampledImage> &image) {
    if (usize(index) < entries.len()) {
        auto &entry = entries[usize(index)];
        if (entry.gpu && rstd::sync::Arc<SampledImage>::ptr_eq(*entry.gpu, image))
            entry.last_visible = visibility_;
    }
}

auto ImageCache::contains_gpu(Serial id, const rstd::sync::Arc<SampledImage> &image) const -> bool {
    if (auto index = cached_index(id)) {
        const auto &entry = entries[usize(*index)];
        return entry.gpu && rstd::sync::Arc<SampledImage>::ptr_eq(*entry.gpu, image);
    }
    return false;
}

static auto held_by_frame(const ImageEntry &entry) -> bool {
    return entry.gpu && entry.gpu->strong_count() > usize(1);
}

void ImageCache::trim_retained() {
    if (!retained_limit)
        return;
    const auto independent = independent_budget();
    const auto idle = [&](const ImageEntry &entry) {
        return entry.gpu && !visible(entry) && (!independent || !held_by_frame(entry));
    };
    const auto unowned_metadata = [&](const ImageEntry &entry) {
        return independent && !entry.gpu && !demanded(entry.id);
    };
    const auto count = entries.len();
    if (*retained_limit == 0) {
        entries.retain([&](const ImageEntry &entry) {
            if (!idle(entry) && !unowned_metadata(entry))
                return true;
            evict(entry);
            return false;
        });
        finish_compaction(count);
        return;
    }
    Serial bytes {};
    Index size {};
    bool stale_metadata {};
    for (const auto &entry : entries) {
        if (idle(entry)) {
            bytes += entry.bytes;
            ++size;
        } else
            stale_metadata |= unowned_metadata(entry);
    }
    const auto max_entries = independent ? max_idle_entries : limits.max_entries;
    if (bytes <= *retained_limit && size <= max_entries && !stale_metadata)
        return;
    struct Age {
        Serial visible, id, bytes;
        auto operator<(const Age &other) const -> bool {
            return visible < other.visible || (visible == other.visible && id < other.id);
        }
    };
    auto age = [](const ImageEntry &entry) {
        return Age { entry.last_visible, entry.id, entry.bytes };
    };
    Option<Age> cutoff;
    if (bytes > *retained_limit || size > max_entries) {
        Vec<Age> candidates;
        candidates.reserve(usize(size));
        for (const auto &entry : entries)
            if (idle(entry))
                candidates.push(age(entry));
        rstd::slice_::sort_unstable_by(candidates.as_mut_slice().as_mut_ref(),
                                       [](const Age &a, const Age &b) {
                                           return a < b;
                                       });
        for (const auto &candidate : candidates) {
            bytes -= candidate.bytes;
            --size;
            cutoff = Some(Age(candidate));
            if (bytes <= *retained_limit && size <= max_entries)
                break;
        }
    }
    entries.retain([&](const ImageEntry &entry) {
        if ((!cutoff || !idle(entry) || *cutoff < age(entry)) && !unowned_metadata(entry))
            return true;
        evict(entry);
        return false;
    });
    finish_compaction(count);
}

auto ImageCache::diagnostics() const -> ImageCacheStats {
    auto result = stats;
    result.indexed_bytes = indexed_bytes_;
    for (const auto &entry : entries) {
        if (!entry.gpu)
            continue;
        const auto bytes = entry.bytes;
        if (visible(entry)) {
            ++result.indexed_active_entries;
            result.indexed_active_gpu_bytes += bytes;
        } else if (held_by_frame(entry)) {
            ++result.indexed_pending_entries;
            result.indexed_pending_gpu_bytes += bytes;
        } else {
            ++result.indexed_idle_entries;
            result.indexed_idle_gpu_bytes += bytes;
        }
    }
    result.independent_idle_budget = independent_budget();
    result.requested_idle_limit_bytes = retained_limit;
    if (result.independent_idle_budget) {
        result.effective_idle_limit_bytes = *retained_limit;
        result.effective_idle_limit_entries = max_idle_entries;
    } else {
        const auto other_bytes = indexed_bytes_ - result.indexed_idle_gpu_bytes;
        const auto available = limits.max_bytes - rstd::cmp::min(limits.max_bytes, other_bytes);
        result.effective_idle_limit_bytes = retained_limit ? rstd::cmp::min(available, *retained_limit) : available;
        result.effective_idle_limit_entries = limits.max_entries - (stats.entries - result.indexed_idle_entries);
    }
    return result;
}

auto ImageCache::reserve_frame(const FramePlan &plan, Index max_extent) -> Result<empty, Error> {
    if (!limits.evict_unused && retained_limit.is_none())
        return Ok(empty {});
    if (!frame_demand_.is_empty())
        frame_demand_.clear();
    frame_demand_bytes_ = 0;
    auto total_entries = stats.entries;
    auto total_bytes = indexed_bytes_;
    const auto independent = independent_budget();
    Vec<ImageResidentRef> residents;
    auto collect = [&](const ImageData &image) -> Result<empty, Error> {
        const auto id = image.id();
        if (demanded(id))
            return Ok(empty {});
        const auto image_bytes = image.byte_size();
        if (auto extent = rstd::cmp::max(image.width(), image.height()); extent > max_extent)
            return Err(Error::limit_exceeded(Stage::ImageCacheLimit, "image_extent"_str, extent, max_extent));
        rstd_try(reserve_image(id, image_bytes));
        if (!independent && !cached_index(id)) {
            ++total_entries;
            total_bytes += image_bytes;
        }
        return Ok(empty {});
    };
    rstd_try(for_each_image_source(plan, collect, independent ? nullptr : &residents));
    if (independent || (total_entries <= limits.max_entries && total_bytes <= limits.max_bytes))
        return Ok(empty {});
    for (const auto &image : residents)
        if (resident_index(image))
            (void)reserve_image(image.id(), image.byte_size());
    const auto count = entries.len();
    // Reserve before resolving indices; completed frames retain their GPU bindings.
    entries.retain([&](const ImageEntry &entry) {
        if (total_entries <= limits.max_entries && total_bytes <= limits.max_bytes)
            return true;
        if (demanded(entry.id))
            return true;
        --total_entries;
        total_bytes -= evict(entry);
        return false;
    });
    finish_compaction(count);
    return Ok(empty {});
}

void ImageCache::clear() {
    entries.clear();
    indices_.clear();
    frame_demand_.clear();
    indexed_bytes_ = stats.gpu_bytes = 0;
    frame_demand_bytes_ = 0;
    stats.entries = 0;
    ++stats.clears;
    index_epoch_ = new_session();
}

auto ImageCache::resolve(const ImageData &data, Index max_extent) -> Result<Index, Error> {
    const auto id = data.id();
    if (auto cached = cached_index(id)) {
        ++stats.hits;
        return Ok(*cached);
    }
    ++stats.misses;
    auto bytes = data.byte_size();
    if (auto extent = rstd::cmp::max(data.width(), data.height()); extent > max_extent)
        return Err(Error::limit_exceeded(Stage::ImageCacheLimit, "image_extent"_str, extent, max_extent));
    if (bytes > limits.max_bytes)
        return Err(Error::limit_exceeded(Stage::ImageCacheLimit, "image_bytes"_str, bytes, limits.max_bytes));
    if (independent_budget()) {
        if (!demanded(id))
            return Err(Error { Stage::ImageCacheLimit });
    } else {
        if (entries.len() >= usize(limits.max_entries))
            return Err(Error::limit_exceeded(Stage::ImageCacheLimit, "image_cache_entries"_str, entries.len() + usize(1), limits.max_entries));
        if (indexed_bytes_ > limits.max_bytes - bytes)
            return Err(Error::limit_exceeded(Stage::ImageCacheLimit, "image_cache_bytes"_str, indexed_bytes_ + bytes, limits.max_bytes));
    }
    const auto index = static_cast<Index>(entries.len().to_primitive());
    auto entry = index_entry(id);
    entries.push(ImageEntry { id, bytes });
    rstd::move(entry.as_Vacant().value).insert({ id, index });
    indexed_bytes_ += bytes;
    stats.entries = index + 1;
    return Ok(index);
}

auto ImageCache::resident_index(const ImageResidentRef &image) const -> Option<Index> {
    const auto index = cached_index(image.id());
    if (!index)
        return None();
    const auto &entry = entries[usize(*index)];
    if (!entry.resident || !entry.gpu || entry.bytes != image.byte_size() ||
        (*entry.gpu)->extent.width != image.width() || (*entry.gpu)->extent.height != image.height())
        return None();
    return index;
}

auto ImageCache::resolve_resident(const ImageResidentRef &image) -> Option<Index> {
    auto index = resident_index(image);
    if (index && independent_budget() && !reserve_image(image.id(), image.byte_size()))
        return None();
    return index;
}

auto ImageCache::upload_sources(const FramePlan &plan) const -> UploadSources {
    UploadSources sources;
    for_each_image_source(plan, [&](const ImageData &data) -> Result<empty, Error> {
        if (auto index = cached_index(data.id()); index && !entries[usize(*index)].resident)
            sources.insert(data.id(), &data);
        return Ok(empty {});
    }).unwrap();
    return sources;
}

auto ImageCache::prepare(Index index, vk::TextureContext &textures, const ImageData *source)
    -> Result<PreparedImage, Error> {
    auto &entry = entries[usize(index)];
    if (entry.resident)
        return Ok(PreparedImage { entry.gpu->clone(), {} });
    if (!source || source->id() != entry.id)
        return Err(Error { Stage::State });
    if (!entry.gpu) {
        auto image = rstd_try(make_sampled(textures, { source->width(), source->height() }, format, source->mip_count()));
        image->bytes = entry.bytes;
        if (source->texture_options() != ImageTextureOptions {}) {
            auto sampler = [&](bool linear) -> Result<ImageSampler, Error> {
                auto lease = rstd_try(make_image_sampler(textures, *source, linear));
                auto handle =
                    rstd_try(vk::native_sampler(lease), Err(Error::texture(Stage::Allocation, rstd::move(_e))));
                return Ok(ImageSampler { rstd::move(lease), handle });
            };
            image->nearest = Some(rstd_try(sampler(false)));
            image->linear = Some(rstd_try(sampler(true)));
            ++stats.sampler_preparations;
        }
        entry.gpu = Some(rstd::move(image));
        stats.gpu_bytes += entry.bytes;
    }
    PreparedImage prepared { entry.gpu->clone(), {} };
    for (Index mip {}; mip < source->mip_count(); ++mip) {
        auto pixels = premultiply_srgb(source->mip_level(mip).unwrap().pixels);
        prepared.uploads.push(rstd_try(make_upload(prepared.gpu.clone(), pixels.as_slice(), mip)));
    }
    return Ok(rstd::move(prepared));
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
