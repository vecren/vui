module;
#include <bit>
#include <cmath>
#include <rstd/macro.hpp>
module vui.render;
import :atlas;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::gpu::detail {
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
    return u64(h ^ (h >> 32));
}

void GlyphCache::clear() {
    pages.clear();
    entries.clear();
    stats.cpu_bytes = stats.gpu_bytes = 0;
    stats.pages = stats.entries = 0;
    ++stats.clears;
    index_epoch_ = new_session();
}

auto GlyphCache::resolve(const FontFace &font, Index glyph, Scalar scale, Index max_extent, Scalar outline,
                         vectext::GlyphRasterOptions options) -> Result<GlyphEntry, Error> {
    const GlyphKey key { font.id(), glyph, scale, outline, options };
    const auto hash = key.hash();
    auto matches = [&](const GlyphEntry &entry) {
        return entry.key == key;
    };
    if (auto hit = entries.find(hash, matches)) {
        ++stats.hits;
        return Ok(GlyphEntry(**hit));
    }
    ++stats.misses;
    if (entries.len() >= usize(limits.max_entries))
        return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_cache_entries"_str, entries.len() + usize(1), limits.max_entries));
    GlyphBitmap bitmap;
    if (outline > 0) {
        auto base = rstd_try(resolve(font, glyph, scale, max_extent, 0, options));
        if (entries.len() >= usize(limits.max_entries))
            return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_cache_entries"_str, entries.len() + usize(1), limits.max_entries));
        if (base.width && base.height) {
            if (!finite(outline) || outline > 64)
                return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_outline"_str, outline, 64));
            auto radius = Index(std::ceil(outline));
            const auto extent = Serial(rstd::cmp::max(base.width, base.height)) + 2 * radius + 2;
            if (extent > max_extent)
                return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_extent"_str, extent, max_extent));
            bitmap.width = base.width + radius * 2;
            bitmap.height = base.height + radius * 2;
            bitmap.origin = { base.bearing.x - radius, base.bearing.y - radius };
            bitmap.coverage.resize(usize(bitmap.width) * usize(bitmap.height), 0);
            struct Neighbor {
                int x, y;
                Scalar weight;
            };
            Vec<Neighbor> neighbors;
            for (int y = -int(radius); y <= int(radius); ++y)
                for (int x = -int(radius); x <= int(radius); ++x) {
                    auto weight = outline + 1 - std::hypot(Scalar(x), Scalar(y));
                    if (weight > 0)
                        neighbors.push({ x, y, weight > 1 ? 1 : weight });
                }
            const auto &page = pages[usize(base.page)];
            const auto *source = page.pixels.data();
            auto *target = bitmap.coverage.data();
            for (Index y {}; y < base.height; ++y)
                for (Index x {}; x < base.width; ++x) {
                    auto coverage = source[(base.y + y) * page.width + base.x + x];
                    if (!coverage)
                        continue;
                    for (const auto &n : neighbors) {
                        auto offset = (y + radius + n.y) * bitmap.width + x + radius + n.x;
                        auto value = static_cast<unsigned char>(std::round(coverage * n.weight));
                        if (value > target[offset])
                            target[offset] = value;
                    }
                }
        }
    } else {
        ++stats.rasterizations;
        bitmap = rstd_try(font.rasterize(glyph, scale, options),
                          Err(Error { Stage::TextRaster, VK_SUCCESS, Some(rstd::move(_e)) }));
    }
    GlyphEntry entry { key };
    entry.width = bitmap.width;
    entry.height = bitmap.height;
    entry.bearing = { bitmap.origin.x, bitmap.origin.y };
    if (bitmap.width && bitmap.height) {
        const auto extent = Serial(rstd::cmp::max(bitmap.width, bitmap.height)) + 2;
        if (extent > max_extent)
            return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_extent"_str, extent, max_extent));
        Index page_index {};
        Index x {}, y {}, row {};
        for (; page_index < pages.len().to_primitive(); ++page_index) {
            auto &page = pages[usize(page_index)];
            x = page.x;
            y = page.y;
            row = page.row_height;
            if (bitmap.width + 2 > page.width || bitmap.height + 2 > page.height)
                continue;
            if (x + bitmap.width + 1 > page.width) {
                x = 1;
                y += row + 2;
                row = 0;
            }
            if (y + bitmap.height + 1 <= page.height)
                break;
        }
        if (page_index == pages.len().to_primitive()) {
            auto width = bitmap.width + 2 > limits.page_extent ? bitmap.width + 2 : limits.page_extent;
            auto height = bitmap.height + 2 > limits.page_extent ? bitmap.height + 2 : limits.page_extent;
            auto bytes = Serial(width) * height;
            if (pages.len() >= usize(limits.max_pages))
                return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_cache_pages"_str, pages.len() + usize(1), limits.max_pages));
            if (auto page_extent = rstd::cmp::max(width, height); page_extent > max_extent)
                return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_page_extent"_str, page_extent, max_extent));
            if (bytes > limits.max_bytes || stats.cpu_bytes > limits.max_bytes - bytes)
                return Err(Error::limit_exceeded(Stage::TextCacheLimit, "glyph_cache_bytes"_str, stats.cpu_bytes + bytes, limits.max_bytes));
            AtlasPage page;
            page.width = width;
            page.height = height;
            page.pixels.reserve(usize(bytes));
            for (Serial i {}; i < bytes; ++i)
                page.pixels.push(0);
            pages.push(rstd::move(page));
            stats.cpu_bytes += bytes;
            stats.pages = static_cast<Index>(pages.len().to_primitive());
            x = y = 1;
            row = 0;
        }
        auto &page = pages[usize(page_index)];
        if (page.gpu.is_some()) {
            stats.gpu_bytes -= Serial(page.width) * page.height;
            page.gpu = None();
        }
        page.resident = false;
        for (Index i {}; i < bitmap.height; ++i)
            rstd::mem::memcpy(page.pixels.as_mut_slice().as_raw_ptr() + (y + i) * page.width + x,
                              bitmap.coverage.as_slice().as_raw_ptr() + i * bitmap.width,
                              usize(bitmap.width));
        page.x = x + bitmap.width + 2;
        page.y = y;
        page.row_height = bitmap.height > row ? bitmap.height : row;
        entry.page = page_index;
        entry.x = x;
        entry.y = y;
    }
    auto slot = entries.entry(hash, matches, [](const GlyphEntry &e) {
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
