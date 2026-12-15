module vui.render:vulkan.atlas;
import :vulkan.renderer;
import :vulkan.sampled;
import :common.memory;
using namespace rstd::prelude;
namespace vui::gpu::detail {
enum class AtlasFormat { Coverage,
                         Color };
struct AtlasPage {
    AtlasFormat format { AtlasFormat::Coverage };
    Index width {}, height {}, x { 1 }, y { 1 }, row_height {};
    Index entries {};
    Serial last_used {};
    MemoryVector<unsigned char> pixels = cache_vector<unsigned char>();
    Option<rstd::sync::Arc<SampledImage>> gpu;
    bool resident {};
    auto bytes_per_pixel() const -> Index { return format == AtlasFormat::Color ? 4 : 1; }
    auto byte_size() const -> Serial { return Serial(width) * height * bytes_per_pixel(); }
    auto texture_format() const -> vrento::TextureFormat {
        return format == AtlasFormat::Color ? vrento::TextureFormat::RGBA8 : vrento::TextureFormat::R8;
    }
    auto prepare_upload(GlyphCoverageMode mode) const -> Result<vrento::texture::TextureUpload, Error>;
};
struct GlyphKey {
    Serial font;
    Index glyph;
    Scalar scale, outline;
    vectext::GlyphRasterOptions options;
    vectext::GlyphForeground foreground;
    auto operator==(const GlyphKey &) const -> bool = default;
    auto hash() const noexcept -> u64;
};
struct GlyphEntry {
    GlyphKey key;
    Index page { ~Index {} }, x {}, y {}, width {}, height {};
    Point bearing;
    Serial empty_last_used {};
};
struct GlyphCache {
    explicit GlyphCache(AtlasFormat format = AtlasFormat::Coverage) : format_(format) {}
    TextCacheLimits limits;
    TextCacheStats stats;
    MemoryVector<AtlasPage> pages = cache_vector<AtlasPage>();
    RenderTable<GlyphEntry> entries { memory_allocator(MemoryKind::RenderCache) };
    // Tracks atlas coordinates, not the sampled texture backing a page.
    auto index_epoch() const -> Serial { return index_epoch_; }
    void begin_frame(Serial default_bytes);
    void touch(Index page_index) { pages[usize(page_index)].last_used = frame_; }
    void clear();
    void set_coverage_mode(GlyphCoverageMode mode);
    auto resolve(const FontFace &font, Index glyph, Scalar scale, Index max_extent, Scalar outline = 0,
                 vectext::GlyphRasterOptions options = {}) -> Result<GlyphEntry, Error>;
    auto resolve_color(const FontFace &font, Index glyph, Scalar scale, Index max_extent,
                       vectext::GlyphRasterOptions options, Color ink) -> Result<Option<GlyphEntry>, Error>;

  private:
    struct Neighbor {
        int x, y;
        Scalar weight;
    };
    MemoryVector<Neighbor> outline_neighbors_ = cache_vector<Neighbor>();
    MemoryVector<unsigned char> outline_pixels_ = cache_vector<unsigned char>();
    AtlasFormat format_;
    GlyphCoverageMode coverage_mode_ { GlyphCoverageMode::UniformContrast };
    Serial index_epoch_ { new_session() };
    Serial frame_ { 1 }, oldest_empty_ {};
    void reset();
    void evict_pages(Serial budget, Serial previous);
    auto find(const GlyphKey &key) -> Option<GlyphEntry>;
    auto insert(GlyphEntry entry, slice<unsigned char> pixels, Index max_extent) -> Result<GlyphEntry, Error>;
};
auto glyph_scale(Transform transform, Scalar surface_scale) -> Result<Scalar, Error>;

} // namespace vui::gpu::detail
