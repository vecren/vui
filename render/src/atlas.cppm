module vui.render:atlas;
import :renderer;
import :sampled;
using namespace rstd::prelude;
namespace vui::gpu::detail {
enum class AtlasFormat { Coverage, Color };
struct AtlasPage {
    AtlasFormat format { AtlasFormat::Coverage };
    Index width {}, height {}, x { 1 }, y { 1 }, row_height {};
    Vec<unsigned char> pixels;
    Option<rstd::sync::Arc<SampledImage>> gpu;
    bool resident {};
    auto bytes_per_pixel() const -> Index { return format == AtlasFormat::Color ? 4 : 1; }
    auto byte_size() const -> Serial { return Serial(width) * height * bytes_per_pixel(); }
    auto texture_format() const -> vrento::TextureFormat {
        return format == AtlasFormat::Color ? vrento::TextureFormat::RGBA8 : vrento::TextureFormat::R8;
    }
};
struct GlyphKey {
    Serial font;
    Index glyph;
    Scalar scale, outline;
    vectext::GlyphRasterOptions options;
    auto operator==(const GlyphKey &) const -> bool = default;
    auto hash() const noexcept -> u64;
};
struct GlyphEntry {
    GlyphKey key;
    Index page { ~Index {} }, x {}, y {}, width {}, height {};
    Point bearing;
};
struct GlyphCache {
    explicit GlyphCache(AtlasFormat format = AtlasFormat::Coverage) : format_(format) {}
    TextCacheLimits limits;
    TextCacheStats stats;
    Vec<AtlasPage> pages;
    rstd::collections::HashTable<GlyphEntry> entries;
    // Tracks atlas coordinates, not the sampled texture backing a page.
    auto index_epoch() const -> Serial { return index_epoch_; }
    void clear();
    auto resolve(const FontFace &font, Index glyph, Scalar scale, Index max_extent, Scalar outline = 0,
                 vectext::GlyphRasterOptions options = {}) -> Result<GlyphEntry, Error>;
    auto resolve_color(const FontFace &font, Index glyph, Scalar scale, Index max_extent,
                       vectext::GlyphRasterOptions options = {}) -> Result<Option<GlyphEntry>, Error>;

  private:
    AtlasFormat format_;
    Serial index_epoch_ { new_session() };
    auto insert(GlyphEntry entry, slice<unsigned char> pixels, Index max_extent) -> Result<GlyphEntry, Error>;
};
auto glyph_scale(Transform transform, Scalar surface_scale) -> Result<Scalar, Error>;

} // namespace vui::gpu::detail
