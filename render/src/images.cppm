module vui.render:images;
import :renderer;
import :sampled;
using namespace rstd::prelude;
namespace vui::gpu::detail {
struct PreparedImage {
    rstd::sync::Arc<SampledImage> gpu;
    Vec<vrento::texture::TextureUpload> uploads;
};
struct ImageEntry {
    Serial id, bytes;
    Option<rstd::sync::Arc<SampledImage>> gpu;
    bool resident {};
    Serial last_visible {};
};
struct ImageCache {
    static constexpr Index max_idle_entries = 65536;
    using UploadSources = rstd::collections::HashMap<Serial, const ImageData *>;
    ImageCacheLimits limits { .evict_unused = true };
    ImageCacheStats stats;
    bool explicit_limits {};
    // Structural changes go through ImageCache to keep vector indices in sync.
    Vec<ImageEntry> entries;
    Option<Serial> retained_limit;
    auto index_epoch() const -> Serial { return index_epoch_; }
    void reset_visibility();
    void mark_visible(Index index, const rstd::sync::Arc<SampledImage> &image);
    void trim_retained();
    auto diagnostics() const -> ImageCacheStats;
    auto contains_gpu(Serial id, const rstd::sync::Arc<SampledImage> &image) const -> bool;
    auto reserve_frame(const FramePlan &plan, Index max_extent) -> Result<empty, Error>;
    void clear();
    auto resolve(const ImageData &data, Index max_extent) -> Result<Index, Error>;
    auto resolve_resident(const ImageResidentRef &image) -> Option<Index>;
    auto upload_sources(const FramePlan &plan) const -> UploadSources;
    auto prepare(Index index, vk::TextureContext &textures, const ImageData *source) -> Result<PreparedImage, Error>;

  private:
    struct IndexedImage {
        Serial id;
        Index index;
    };
    rstd::collections::HashTable<IndexedImage> indices_;
    rstd::collections::HashTable<Serial> frame_demand_;
    Serial index_epoch_ { new_session() };
    Serial visibility_ { 1 };
    Serial indexed_bytes_ {};
    Serial frame_demand_bytes_ {};
    auto cached_index(Serial id) const -> Option<Index>;
    auto resident_index(const ImageResidentRef &image) const -> Option<Index>;
    auto index_entry(Serial id) -> decltype(indices_)::Entry;
    auto reserve_image(Serial id, Serial bytes) -> Result<empty, Error>;
    auto demanded(Serial id) const -> bool;
    auto visible(const ImageEntry &entry) const -> bool { return entry.last_visible == visibility_; }
    auto independent_budget() const -> bool { return retained_limit.is_some() && !explicit_limits; }
    void finish_compaction(usize previous_count);
    auto evict(const ImageEntry &entry) -> Serial;
};

auto premultiply_srgb(slice<unsigned char> pixels) -> Vec<unsigned char>;

} // namespace vui::gpu::detail
