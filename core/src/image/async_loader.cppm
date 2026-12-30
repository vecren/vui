export module vui:image.async_loader;
#if !(defined(__wasm32__) && __is_target_os(unknown))
import :image.animation;
import :image.loader;
import :image.reader;
import :types;
import rstd;

using namespace rstd::prelude;
using rstd::async::RuntimeHandle;
using rstd::async::coro;
using rstd::sync::Arc;
using rstd::sync::Weak;

export namespace vui {
enum class AsyncImageState { Absent,
                             Pending,
                             Metadata,
                             Partial,
                             AwaitingRaster,
                             Validated,
                             Ready,
                             Failed };

struct AsyncImageStamp {
    AsyncImageState status { AsyncImageState::Absent };
    Serial image {}, resident_ticket {};
    Option<ImageReadStage> error;
    bool sufficient {}, resident_bound {};
    auto operator==(const AsyncImageStamp &) const -> bool = default;
};

struct AsyncImageSample {
    AsyncImageState status { AsyncImageState::Absent };
    Option<ImageData> image;
    Option<ImageResidentRequest> resident;
    Index intrinsic_width {}, intrinsic_height {};
    Option<ImageReadStage> error;
    // A smaller fallback can be Ready while another decode is still needed.
    bool sufficient {};
    bool resident_bound {};
    bool animated {};

    auto stamp() const -> AsyncImageStamp;
};

struct AsyncImageRequest {
    ImageConfiguration configuration;
    ImageFit fit { ImageFit::Contain };
    bool pixels_only {};
};

class AsyncImageInput {
    struct Raster {
        ImageData image;
        ImageRasterSpec spec;
    };
    Option<Raster> raster_;
    Option<rstd::bytes::Bytes> bytes_;
    Option<rstd::io::ReadRange> range_;

    AsyncImageInput() = default;

  public:
    explicit AsyncImageInput(rstd::bytes::Bytes bytes);
    explicit AsyncImageInput(rstd::io::ReadRange range);
    // A display variant of an already decoded image. Use a distinct key for each raster spec.
    AsyncImageInput(const ImageData &image, ImageRasterSpec spec);
    auto clone() const -> AsyncImageInput;
    auto decode(const ImageDecodeSpec &spec,
                rstd::alloc::SharedAllocator working = image_allocator(ImageMemoryKind::Decode)) const
        -> Result<DecodedImage, ImageReadError>;
    auto open_animation(const ImageDecodeSpec &spec,
                        rstd::alloc::SharedAllocator working = image_allocator(ImageMemoryKind::Decode),
                        ImageAnimationLoop loop = ImageAnimationLoop::Source, ImageAnimationCache cache = {}) const
        -> Result<ImageAnimation, ImageReadError>;
};

struct AsyncImageLoaderState;

class AsyncImageCancellation {
    struct State;
    Arc<State> state_;

    explicit AsyncImageCancellation(Arc<State> state);
    static auto try_make() -> Option<AsyncImageCancellation>;
    void cancel() const;
    friend struct AsyncImageLoaderState;

  public:
    AsyncImageCancellation(AsyncImageCancellation &&) noexcept;
    auto operator=(AsyncImageCancellation &&) noexcept -> AsyncImageCancellation &;
    ~AsyncImageCancellation();
    auto clone() const -> AsyncImageCancellation;
    auto cancelled() const -> bool;
    void on_cancel(Box<rstd::dyn<Fn<void()>>> action) const;
};

struct AsyncImageCacheLookup {
    using Store = rstd::dyn<Fn<void(const DecodedImage &)>>;
    // A hit must match the requested decode and include the original intrinsic size.
    Option<DecodedImage> hit;
    // Called only for a validated decode of the original input on a miss.
    Option<Box<Store>> store;
};

enum class ImagePlayback { Still,
                           FirstFrame,
                           Animated };

struct AsyncImageSource {
    struct Open {
        using Callback = rstd::dyn<Fn<coro<Result<AsyncImageInput, ImageReadError>>(AsyncImageCancellation)>>;
        Option<Box<Callback>> callback;
        Option<Arc<AsyncImageInput>> input;
        Open() = default;
        Open(Box<Callback> value) : callback(Some(rstd::move(value))) {}
        Open(AsyncImageInput value) : input(Some(Arc<AsyncImageInput>::make_in(image_allocator(ImageMemoryKind::Control), rstd::move(value)))) {}
    };
    using Decode = rstd::dyn<Fn<Result<DecodedImage, ImageReadError>(
        const AsyncImageInput &, const ImageDecodeSpec &, rstd::alloc::SharedAllocator, const AsyncImageCancellation &)>>;
    using Lookup = rstd::dyn<Fn<AsyncImageCacheLookup(const ImageDecodeSpec &, rstd::alloc::SharedAllocator)>>;
    // Leave open empty for a push source supplied through append and finish.
    Open open;
    ImageReadOptions options;
    bool allow_gif_first_frame {};
    bool retain_cpu { true };
    bool retain_gpu { true };
    // Runs on the blocking worker after decoding, before publishing pixels.
    Option<Box<rstd::dyn<Fn<Result<empty, ImageReadError>()>>>> validate;
    // Both cache callbacks run on the decode worker. An empty result falls back to the input.
    Option<Box<Lookup>> lookup;
    // Replaces input.decode on cache misses. Honor the requested size, limits and intrinsic dimensions.
    Option<Box<Decode>> decode;
    // Applied to the display result after custom decode, validation and disk cache callbacks.
    bool compress_texture {};
    // Generate mip levels for completed static rasters within max_decoded_bytes.
    bool generate_mipmaps {};
    // Cached animation frames inherit retain_gpu unless the source specifies a separate policy.
    Option<bool> retain_animation_gpu;
    ImagePlayback playback { ImagePlayback::Still };
    // For push inputs, pause after opening a static image until select_raster supplies the paint size.
    bool defer_raster {};
    Option<ImageRasterSpec> raster;
    // Minimum delay between partial frames. Metadata and final input bypass it.
    unsigned preview_interval_ms { 120 };
};

struct AsyncImageLoaderOptions {
    // Sources in use can exceed this limit.
    usize max_sources { 512 };
    unsigned concurrency { 4 };
    Serial retained_bytes { 16 * 1024 * 1024 };
    // Zero makes opening and decoding share concurrency.
    unsigned opening_concurrency {};
    Option<rstd::alloc::SharedAllocator> working_allocator;
    Option<Arc<rstd::async::Semaphore>> decode_slots;
};

class AsyncImageLease {
    Option<Weak<AsyncImageLoaderState>> owner_;
    Option<ImageKey> key_;
    Serial id_ {};

    AsyncImageLease(Weak<AsyncImageLoaderState> owner, ImageKey key, Serial id);
    friend class AsyncImageLoader;

  public:
    AsyncImageLease() = default;
    AsyncImageLease(const AsyncImageLease &) = delete;
    AsyncImageLease(AsyncImageLease &&other) noexcept;
    auto operator=(AsyncImageLease &&other) noexcept -> AsyncImageLease &;
    ~AsyncImageLease();
    void reset();
};

// Call on the owner thread, including lease destruction. The runtime outlives the loader.
class AsyncImageLoader {
    Arc<AsyncImageLoaderState> state_;

  public:
    // wake is also called on workers and must schedule the owner's advance.
    AsyncImageLoader(RuntimeHandle runtime, Arc<rstd::dyn<Fn<void()>>> wake,
                     AsyncImageLoaderOptions options = {});
    AsyncImageLoader(const AsyncImageLoader &) = delete;
    auto operator=(const AsyncImageLoader &) -> AsyncImageLoader & = delete;
    ~AsyncImageLoader();

    auto sample(const ImageKey &key, const AsyncImageRequest &request) const -> AsyncImageSample;
    // Equal keys identify interchangeable encoded input, policy, and read options.
    // Omitting source observes results without requesting work.
    auto watch(ImageKey key, AsyncImageRequest request, Option<AsyncImageSource> source,
               AsyncImageStamp seen, Box<rstd::dyn<Fn<void()>>> changed) -> AsyncImageLease;
    // Feed disjoint pieces, then supply the authoritative complete input once.
    void append(const ImageKey &key, rstd::bytes::Bytes chunk);
    void finish(const ImageKey &key, rstd::bytes::Bytes complete);
    // A missing target validates the stream without retaining display pixels.
    void select_raster(const ImageKey &key, Option<ImageRasterSpec> raster);
    void set_playing(const ImageKey &key, bool playing);
    void advance();
    // Cancels work and invalidates outstanding leases for one source.
    void invalidate(const ImageKey &key);
    // Cancels requests and invalidates the outstanding leases.
    void reset();
    // Use the same source key and freshness rules as watch(). Pass the handle to open_animation on a worker.
    auto animation_cache(const ImageKey &key) -> ImageAnimationCache;
    void set_retained_bytes(Serial bytes);
    void set_surface_generation(Serial generation);
    void observe_resident(Serial generation, slice<ImageResidentResult> results);
    void observe_resident(slice<ImageResidentResult> results);
    // Counts idle decoded images and retained animation sequences, including frames being collected.
    auto stats() const -> ImageLoaderStats;
};
} // namespace vui
#endif
