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
    ImageData data;
    Option<rstd::sync::Arc<SampledImage>> gpu;
    bool resident{}, visible{};
};
struct ImageCache {
    ImageCacheLimits limits;
    ImageCacheStats stats;
    Vec<ImageEntry> entries;
    Option<Serial> retained_limit;
    auto index_epoch() const -> Serial { return index_epoch_; }
    void reset_visibility();
    void mark_visible(Index index, const rstd::sync::Arc<SampledImage> &image);
    void trim_retained();
    auto reserve_frame(const FramePlan &plan, Index max_extent) -> Result<empty, Error>;
    void clear();
    auto resolve(const ImageData &data, Index max_extent) -> Result<Index, Error>;
    auto prepare(Index index, vk::TextureContext &textures) -> Result<PreparedImage, Error>;

  private:
    Serial index_epoch_{new_session()};
    auto evict(const ImageEntry &entry) -> Serial;
};

auto premultiply_srgb(slice<unsigned char> pixels) -> Vec<unsigned char>;

} // namespace vui::gpu::detail
