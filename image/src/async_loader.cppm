export module vui.image:async_loader;
import :loader;
import :reader;
import rstd;

using namespace rstd::prelude;
using rstd::async::RuntimeHandle;
using rstd::async::coro;
using rstd::sync::Arc;
using rstd::sync::Weak;

export namespace vui {
enum class AsyncImageState { Absent,
                             Pending,
                             Ready,
                             Failed };

struct AsyncImageStamp {
    AsyncImageState status { AsyncImageState::Absent };
    Serial image {}, resident_ticket {};
    auto operator==(const AsyncImageStamp &) const -> bool = default;
};

struct AsyncImageSample {
    AsyncImageState status { AsyncImageState::Absent };
    Option<ImageData> image;
    Option<ImageResidentRequest> resident;

    auto stamp() const -> AsyncImageStamp;
};

struct AsyncImageRequest {
    ImageConfiguration configuration;
    ImageFit fit { ImageFit::Contain };
    bool pixels_only {};
};

class AsyncImageInput {
    Option<rstd::bytes::Bytes> bytes_;
    Option<rstd::io::ReadRange> range_;

  public:
    explicit AsyncImageInput(rstd::bytes::Bytes bytes);
    explicit AsyncImageInput(rstd::io::ReadRange range);
    auto decode(const ImageDecodeSpec &spec) const -> Result<DecodedImage, ImageReadError>;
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

struct AsyncImageSource {
    Box<rstd::dyn<Fn<coro<Result<AsyncImageInput, ImageReadError>>(AsyncImageCancellation)>>> open;
    ImageReadOptions options;
    bool allow_gif_first_frame {};
};

struct AsyncImageLoaderOptions {
    // Sources in use can exceed this limit.
    usize max_sources { 512 };
    unsigned concurrency { 4 };
    Serial retained_bytes { 16 * 1024 * 1024 };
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
    // Equal keys identify interchangeable encoded input and read options.
    // Omitting source observes results without requesting work.
    auto watch(ImageKey key, AsyncImageRequest request, Option<AsyncImageSource> source,
               AsyncImageStamp seen, Box<rstd::dyn<Fn<void()>>> changed) -> AsyncImageLease;
    void advance();
    // Cancels requests and invalidates the outstanding leases.
    void reset();
    void set_retained_bytes(Serial bytes);
    void observe_resident(slice<ImageResidentResult> results);
    // Counts idle decoded pixels.
    auto stats() const -> ImageLoaderStats;
};
} // namespace vui
