module;
#include <array>
#include <bit>
#include <cmath>
#include <rstd/macro.hpp>
module vui.render;
import :atlas;
import :memory;
import licolor;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::gpu::detail {
namespace {
constexpr auto boosted_coverage(unsigned value) -> float {
    // Quantize the default contrast to the precision of the A8 scaler.
    constexpr float contrast = 128.0f / 255.0f;
    const float coverage = float(value) / 255.0f;
    return coverage + (1.0f - coverage) * contrast * coverage;
}

constexpr auto uniform_coverage_lut = [] {
    std::array<unsigned char, 256> table {};
    for (unsigned i {}; i < table.size(); ++i)
        table[i] = static_cast<unsigned char>(boosted_coverage(i) * 255.0f + 0.5f);
    return table;
}();

auto encoded_coverage_lut() -> const std::array<unsigned char, 256> & {
    // Coverage for black on white when blending encoded colors.
    static const auto table = [] {
        std::array<unsigned char, 256> result {};
        for (unsigned i {}; i < result.size(); ++i) {
            const auto background = licolor::to_encoded(licolor::LinearSrgb { f64(1.0f - boosted_coverage(i)) });
            result[i] = static_cast<unsigned char>((1.0 - background.r.to_primitive()) * 255.0 + 0.5);
        }
        return result;
    }();
    return table;
}
}

auto AtlasPage::prepare_upload(GlyphCoverageMode mode) const -> Result<vrento::texture::TextureUpload, Error> {
    if (format == AtlasFormat::Color)
        return Ok(make_upload(**gpu, pixels.as_slice()));

    // Outlines read the original coverage from the CPU page.
    auto output = rstd_try(rstd::bytes::BytesMut::try_with_capacity_in(
                               pixels.len(),
                               memory_allocator(MemoryKind::RenderFrame)),
                           Err(Error { Stage::Allocation, VK_ERROR_OUT_OF_HOST_MEMORY }));
    const auto &coverage_lut =
        mode == GlyphCoverageMode::LuminanceAdaptive ? encoded_coverage_lut() : uniform_coverage_lut;
    [[unsafe]] {
        auto *dst = output.data();
        const auto *src = pixels.data();
        for (rstd::size_t i {}; i < pixels.len().to_primitive(); ++i)
            dst[i] = static_cast<byte>(coverage_lut[src[i]]);
        output.advance_mut_unchecked(pixels.len());
    }
    return Ok(make_upload(**gpu, output.freeze()));
}

auto GlyphKey::hash() const noexcept -> u64 {
    Serial h = font;
    auto mix = [&](Serial word) {
        h = (std::rotl(h, 5) ^ word) * 0x517cc1b727220a95ULL;
    };
    auto bits = [](Scalar value) {
        return std::bit_cast<Serial>(value == 0 ? Scalar {} : value);
    };
    mix(glyph);
    mix(bits(scale));
    mix(bits(outline));
    mix(static_cast<Serial>(options.hinting));
    mix(options.x_phase);
    mix(options.autohint);
    mix(Serial(foreground.r) << 16 | Serial(foreground.g) << 8 | foreground.b);
    return u64(h ^ (h >> 32));
}

void GlyphCache::reset() {
    pages = cache_vector<AtlasPage>();
    entries = RenderTable<GlyphEntry>::make_in(memory_allocator(MemoryKind::RenderCache));
    outline_neighbors_ = cache_vector<Neighbor>();
    outline_pixels_ = cache_vector<unsigned char>();
    stats.cpu_bytes = stats.gpu_bytes = 0;
    stats.pages = stats.entries = 0;
    frame_ = 1;
    oldest_empty_ = 0;
    index_epoch_ = new_session();
}

void GlyphCache::clear() {
    reset();
    ++stats.clears;
}

void GlyphCache::begin_frame(Serial default_bytes) {
    if (entries.is_empty())
        return;
    if (!limits.max_idle_frames || frame_ == ~Serial {}) {
        stats.evictions += stats.entries;
        stats.evicted_pages += stats.pages;
        reset();
        return;
    }
    const auto previous = frame_++;
    // Empty glyphs occupy only the index. Recheck their oldest timestamp lazily.
    const bool pressure = stats.entries > limits.retention_entries;
    if (oldest_empty_ && (previous - oldest_empty_ >= limits.max_idle_frames ||
                          (pressure && oldest_empty_ != previous))) {
        oldest_empty_ = 0;
        entries.retain([&](const GlyphEntry &entry) {
            if (entry.page != ~Index {})
                return true;
            if ((pressure && entry.empty_last_used != previous) ||
                previous - entry.empty_last_used >= limits.max_idle_frames)
                return false;
            if (!oldest_empty_ || entry.empty_last_used < oldest_empty_)
                oldest_empty_ = entry.empty_last_used;
            return true;
        });
    }

    evict_pages(limits.retention_bytes ? limits.retention_bytes : default_bytes, previous);
    const auto retained = Index(entries.len().to_primitive());
    if (retained < stats.entries) {
        stats.evictions += stats.entries - retained;
        stats.entries = retained;
        if (entries.len() <= entries.capacity() / usize(4))
            (void)entries.try_shrink_to(entries.len(), [](const GlyphEntry &entry) {
                return entry.key.hash();
            });
    }
}

void GlyphCache::evict_pages(Serial budget, Serial previous) {
    auto remaining = Index(entries.len().to_primitive());
    const auto over_budget = [&] {
        return stats.cpu_bytes > budget || remaining > limits.retention_entries;
    };
    auto cold = frame_vector<Index>();
    for (Index i {}; i < stats.pages; ++i) {
        const auto used = pages[usize(i)].last_used;
        // Keep a working set larger than the soft budget if every frame needs it.
        if (used != previous && (over_budget() || previous - used >= limits.max_idle_frames))
            cold.push(Index(i));
    }
    if (cold.is_empty())
        return;
    rstd::slice_::sort_unstable_by(cold.as_mut_slice().as_mut_ref(), [&](Index a, Index b) {
        const auto x = pages[usize(a)].last_used;
        const auto y = pages[usize(b)].last_used;
        return x == y ? a > b : x < y;
    });
    auto remap = frame_vector<Index>();
    remap.resize(pages.len(), Index {});
    for (Index i : cold) {
        const auto &page = pages[usize(i)];
        if (!over_budget() && previous - page.last_used < limits.max_idle_frames)
            break;
        remap[usize(i)] = ~Index {};
        stats.cpu_bytes -= page.byte_size();
        if (page.gpu)
            stats.gpu_bytes -= page.byte_size();
        remaining -= page.entries;
    }

    // The next draw-block lookup must discard UVs from the old page numbering.
    usize old {};
    Index next {};
    pages.retain([&](const AtlasPage &) {
        auto &index = remap[old++];
        if (index == ~Index {})
            return false;
        index = next++;
        return true;
    });
    entries.retain([&](GlyphEntry &entry) {
        if (entry.page == ~Index {})
            return true;
        entry.page = remap[usize(entry.page)];
        return entry.page != ~Index {};
    });
    stats.evicted_pages += stats.pages - next;
    stats.pages = next;
    index_epoch_ = new_session();
    if (!next) {
        pages = cache_vector<AtlasPage>();
        outline_neighbors_ = cache_vector<Neighbor>();
        outline_pixels_ = cache_vector<unsigned char>();
    }
}

auto GlyphCache::find(const GlyphKey &key) -> Option<GlyphEntry> {
    auto hit = entries.find_mut(key.hash(), [&](const GlyphEntry &entry) {
        return entry.key == key;
    });
    if (!hit) {
        ++stats.misses;
        return None();
    }
    ++stats.hits;
    auto &entry = **hit;
    if (entry.page == ~Index {})
        entry.empty_last_used = frame_;
    else
        touch(entry.page);
    return Some(GlyphEntry(entry));
}

void GlyphCache::set_coverage_mode(GlyphCoverageMode mode) {
    if (coverage_mode_ == mode)
        return;
    coverage_mode_ = mode;
    for (auto &page : pages) {
        page.gpu = None();
        page.resident = false;
    }
    stats.gpu_bytes = 0;
}

auto GlyphCache::resolve(const FontFace &font, Index glyph, Scalar scale, Index max_extent, Scalar outline,
                         vectext::GlyphRasterOptions options) -> Result<GlyphEntry, Error> {
    if (format_ != AtlasFormat::Coverage)
        return Err(Error { Stage::Unsupported });
    const GlyphKey key { font.id(), glyph, scale, outline, options };
    if (auto hit = find(key))
        return Ok(rstd::move(*hit));
    if (entries.len() >= usize(limits.max_entries))
        return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_cache_entries"_str, entries.len() + usize(1), limits.max_entries));
    if (outline > 0) {
        auto base = rstd_try(resolve(font, glyph, scale, max_extent, 0, options));
        if (entries.len() >= usize(limits.max_entries))
            return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_cache_entries"_str, entries.len() + usize(1), limits.max_entries));
        if (base.width && base.height) {
            const auto rounded = std::ceil(outline);
            const auto extent = Scalar(rstd::cmp::max(base.width, base.height)) + 2 * rounded + 2;
            if (!finite(extent) || extent > max_extent)
                return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_extent"_str, extent, max_extent));
            const auto radius = Index(rounded);
            const auto width = base.width + radius * 2;
            const auto height = base.height + radius * 2;
            const auto size = usize(width).checked_mul(usize(height));
            if (!size)
                return Err(Error { Stage::TextCacheLimit });
            outline_pixels_.clear();
            outline_pixels_.resize(*size, 0);
            outline_neighbors_.clear();
            for (int y = -int(radius); y <= int(radius); ++y)
                for (int x = -int(radius); x <= int(radius); ++x) {
                    auto weight = outline + 1 - std::hypot(Scalar(x), Scalar(y));
                    if (weight > 0)
                        outline_neighbors_.push({ x, y, weight > 1 ? 1 : weight });
                }
            const auto &page = pages[usize(base.page)];
            const auto *source = page.pixels.data();
            auto *target = outline_pixels_.data();
            for (Index y {}; y < base.height; ++y)
                for (Index x {}; x < base.width; ++x) {
                    auto coverage = source[Serial(base.y + y) * page.width + base.x + x];
                    if (!coverage)
                        continue;
                    for (const auto &n : outline_neighbors_) {
                        auto offset = Serial(y + radius + n.y) * width + x + radius + n.x;
                        auto value = static_cast<unsigned char>(std::round(coverage * n.weight));
                        if (value > target[offset])
                            target[offset] = value;
                    }
                }
            return insert({ key, ~Index {}, 0, 0, width, height, { base.bearing.x - radius, base.bearing.y - radius } },
                          outline_pixels_.as_slice(),
                          max_extent);
        }
        return insert({ key }, {}, max_extent);
    }
    ++stats.rasterizations;
    auto bitmap = rstd_try(font.rasterize(glyph, scale, options),
                           Err(Error { Stage::TextRaster, VK_SUCCESS, Some(rstd::move(_e)) }));
    return insert({ key, ~Index {}, 0, 0, bitmap.width, bitmap.height, { bitmap.origin.x, bitmap.origin.y } },
                  bitmap.coverage.as_slice(),
                  max_extent);
}

auto GlyphCache::resolve_color(const FontFace &font, Index glyph, Scalar scale, Index max_extent,
                               vectext::GlyphRasterOptions options, Color ink) -> Result<Option<GlyphEntry>, Error> {
    if (format_ != AtlasFormat::Color)
        return Err(Error { Stage::Unsupported });
    vectext::GlyphForeground foreground;
    if (ink.a > 0 && font.color_uses_foreground(glyph)) {
        const auto channel = [&](float value) -> unsigned char {
            const auto srgb = licolor::to_encoded(licolor::LinearSrgb { f64(value / ink.a) }).r;
            return static_cast<unsigned char>(srgb.to_primitive() * 255 + .5);
        };
        foreground = { channel(ink.r), channel(ink.g), channel(ink.b) };
    }
    const GlyphKey key { font.id(), glyph, scale, 0, options, foreground };
    if (auto hit = find(key))
        return Ok(rstd::move(hit));
    if (entries.len() >= usize(limits.max_entries))
        return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_cache_entries"_str, entries.len() + usize(1), limits.max_entries));
    ++stats.rasterizations;
    auto bitmap = rstd_try(font.rasterize_color(glyph, scale, options, foreground),
                           Err(Error { Stage::TextRaster, VK_SUCCESS, Some(rstd::move(_e)) }));
    if (!bitmap)
        return Ok(None());
    auto entry = rstd_try(insert({ key, ~Index {}, 0, 0, bitmap->width, bitmap->height, { bitmap->origin.x, bitmap->origin.y } }, bitmap->rgba.as_slice(), max_extent));
    return Ok(Some(rstd::move(entry)));
}

auto GlyphCache::insert(GlyphEntry entry, slice<unsigned char> pixels, Index max_extent) -> Result<GlyphEntry, Error> {
    const auto width = entry.width;
    const auto height = entry.height;
    if (width && height) {
        const auto extent = Serial(rstd::cmp::max(width, height)) + 2;
        if (extent > max_extent)
            return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_extent"_str, extent, max_extent));
        Index page_index {};
        Index x {}, y {}, row {};
        for (; page_index < pages.len().to_primitive(); ++page_index) {
            auto &page = pages[usize(page_index)];
            x = page.x;
            y = page.y;
            row = page.row_height;
            if (width + 2 > page.width || height + 2 > page.height)
                continue;
            if (Serial(x) + width + 1 > page.width) {
                x = 1;
                if (Serial(y) + row + 2 > page.height)
                    continue;
                y += row + 2;
                row = 0;
            }
            if (Serial(y) + height + 1 <= page.height)
                break;
        }
        if (page_index == pages.len().to_primitive()) {
            AtlasPage page { .format = format_, .width = rstd::cmp::max(width + 2, limits.page_extent), .height = rstd::cmp::max(height + 2, limits.page_extent) };
            if (pages.len() >= usize(limits.max_pages))
                return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_cache_pages"_str, pages.len() + usize(1), limits.max_pages));
            if (auto page_extent = rstd::cmp::max(page.width, page.height); page_extent > max_extent)
                return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_page_extent"_str, page_extent, max_extent));
            if (Serial(page.width) * page.height > ~Serial {} / page.bytes_per_pixel())
                return Err(Error { Stage::TextCacheLimit });
            const auto bytes = page.byte_size();
            if (bytes > usize::MAX.to_primitive() || bytes > limits.max_bytes || stats.cpu_bytes > limits.max_bytes - bytes)
                return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_cache_bytes"_str, stats.cpu_bytes + bytes, limits.max_bytes));
            page.pixels.resize(usize(bytes), 0);
            pages.push(rstd::move(page));
            stats.cpu_bytes += bytes;
            stats.pages = static_cast<Index>(pages.len().to_primitive());
            x = y = 1;
            row = 0;
        }
        auto &page = pages[usize(page_index)];
        if (page.gpu.is_some()) {
            stats.gpu_bytes -= page.byte_size();
            page.gpu = None();
        }
        page.resident = false;
        const auto bpp = page.bytes_per_pixel();
        const auto row_bytes = Serial(width) * bpp;
        for (Index i {}; i < height; ++i)
            rstd::mem::memcpy(page.pixels.as_mut_slice().as_raw_ptr() + (Serial(y + i) * page.width + x) * bpp,
                              pixels.as_raw_ptr() + i * row_bytes,
                              usize(row_bytes));
        page.x = Serial(x) + width + 2 > page.width ? page.width : x + width + 2;
        page.y = y;
        page.row_height = height > row ? height : row;
        entry.page = page_index;
        entry.x = x;
        entry.y = y;
        ++page.entries;
        touch(page_index);
    } else {
        entry.empty_last_used = frame_;
        if (!oldest_empty_)
            oldest_empty_ = frame_;
    }
    auto slot = entries.entry(entry.key.hash(), [&](const GlyphEntry &value) {
        return value.key == entry.key;
    },
                              [](const GlyphEntry &e) {
                                  return e.key.hash();
                              });
    rstd::move(slot.as_Vacant().value).insert(GlyphEntry(entry));
    stats.entries = static_cast<Index>(entries.len().to_primitive());
    return Ok(rstd::move(entry));
}

auto glyph_scale(Transform transform, Scalar surface_scale) -> Result<Scalar, Error> {
    auto aa = transform.a * transform.a + transform.b * transform.b;
    auto bb = transform.c * transform.c + transform.d * transform.d;
    auto ab = transform.a * transform.c + transform.b * transform.d;
    auto magnitude = std::sqrt((aa + bb + std::hypot(aa - bb, 2 * ab)) / 2);
    auto scale = std::ceil(magnitude * surface_scale * 8) / 8;
    if (!finite(scale) || scale > 64)
        return Err(Error { Stage::Unsupported });
    return Ok(scale < 0.125 ? 0.125 : scale);
}
} // namespace vui::gpu::detail
