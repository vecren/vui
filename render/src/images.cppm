module vui.render:images;
import :renderer;
import :sampled;
using namespace rstd::prelude;
namespace vui::gpu::detail {
using ImageUploadSources = rstd::collections::HashMap<Serial, const ImageData *>;
struct PreparedImage {
    rstd::sync::Arc<SampledImage> gpu;
    Vec<vrento::texture::TextureUpload> uploads;
};
struct ImageRegistry {
    ImageCacheStats stats;
    auto reuse(Serial id) -> Option<rstd::sync::Arc<SampledImage>>;
    auto upload(vk::TextureContext &textures, const ImageData &source) -> Result<PreparedImage, Error>;
    void submitted(Serial id, const rstd::sync::Arc<SampledImage> &image);
    void prune();
    auto diagnostics() const -> ImageCacheStats;
    void clear();

  private:
    rstd::collections::HashMap<Serial, rstd::sync::Weak<SampledImage>> images_;
};
struct ImageRetention {
    auto eligible(Serial bytes) const -> bool { return limit_ && bytes <= limit_; }
    void sampled(Serial id, const rstd::sync::Arc<SampledImage> &image, bool retain);
    void set_limit(Serial bytes);
    void trim();
    void clear();
    void diagnose(ImageCacheStats &stats);

  private:
    rstd::collections::LruMap<Serial, rstd::sync::Arc<SampledImage>> images_;
    Serial limit_ {}, evictions_ {};
};

auto image_upload_sources(const FramePlan &plan) -> ImageUploadSources;
auto premultiply_srgb(slice<unsigned char> pixels) -> Vec<unsigned char>;

} // namespace vui::gpu::detail
