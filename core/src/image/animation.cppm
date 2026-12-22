export module vui:image.animation;
#if !(defined(__wasm32__) && __is_target_os(unknown))
import :image.reader;
import :image.memory;
import :image.types;
import :types;
import rstd;

using namespace rstd::prelude;
using rstd::alloc::SharedAllocator;
using rstd::bytes::Bytes;
using rstd::io::ReadRange;
using rstd::time::Duration;
using rstd::time::Instant;

export namespace vui {
enum class ImageAnimationLoop { Source,
                                Repeat };

enum class ImageAnimationFormat { Unknown,
                                  Gif,
                                  Webp,
                                  Jxl };

struct DecodedAnimationFrame {
    DecodedImage frame;
    Duration duration;
    ImageAnimationFormat format { ImageAnimationFormat::Unknown };
};

// A source-scoped handle. The loader owns the pixels and can evict them at any time.
class ImageAnimationCache {
    friend class AsyncImageLoader;
    friend struct AsyncImageLoaderState;
    friend class ImageAnimation;
    struct State;
    using Storage = ::alloc::boxed::Box<State, SharedAllocator>;
    Option<Storage> state_;
    explicit ImageAnimationCache(Storage state);
    auto bind(const ImageDecodeSpec &spec) -> bool;
    auto frame(usize index, Option<u32> &end) -> Option<DecodedAnimationFrame>;
    void append(usize index, DecodedAnimationFrame &frame);
    void complete(usize count, u32 loops);

  public:
    ImageAnimationCache();
    ImageAnimationCache(ImageAnimationCache &&) noexcept;
    auto operator=(ImageAnimationCache &&) noexcept -> ImageAnimationCache &;
    ~ImageAnimationCache();
};

class ImageAnimation {
    struct State;
    using Storage = ::alloc::boxed::Box<State, SharedAllocator>;
    Option<Storage> state_;
    bool failed_ {};
    explicit ImageAnimation(Storage state);

  public:
    ImageAnimation(ImageAnimation &&other) noexcept;
    auto operator=(ImageAnimation &&other) noexcept -> ImageAnimation &;
    ~ImageAnimation();

    // Keeps the encoded source alive, including when restarting a loop.
    static auto open(Bytes source, const ImageDecodeSpec &spec, SharedAllocator memory = image_allocator(ImageMemoryKind::Decode),
                     ImageAnimationLoop loop = ImageAnimationLoop::Source, ImageAnimationCache cache = {})
        -> Result<ImageAnimation, ImageReadError>;
    static auto open(ReadRange source, const ImageDecodeSpec &spec, SharedAllocator memory = image_allocator(ImageMemoryKind::Decode),
                     ImageAnimationLoop loop = ImageAnimationLoop::Source, ImageAnimationCache cache = {})
        -> Result<ImageAnimation, ImageReadError>;
    // Read an absolute zero-based frame and resume playback after it. A miss may decode from the start.
    auto seek_frame(usize index) -> Result<DecodedAnimationFrame, ImageReadError>;
    // Consumes a cached frame only. On a miss call next() on a decode worker.
    auto next_cached() -> Option<DecodedAnimationFrame>;
    auto next() -> Result<Option<DecodedAnimationFrame>, ImageReadError>;
};

class ImagePlaybackClock {
    Option<Instant> deadline_;
    Option<Duration> remaining_;

  public:
    static auto frame_time(Duration duration) noexcept -> Duration {
        return rstd::cmp::max(duration, Duration::from_millis(u64(10)));
    }

    void update(Instant now, bool playing, Duration duration) noexcept {
        if (!playing) {
            if (auto deadline = deadline_.take())
                remaining_ = Some(now < *deadline ? *deadline - now : Duration {});
        } else if (!deadline_) {
            deadline_ = now.checked_add(remaining_.take().unwrap_or(frame_time(duration)));
        }
    }

    auto due(Instant now) const noexcept -> bool { return deadline_ && now >= *deadline_; }
    auto deadline() const noexcept -> Option<Instant> { return deadline_; }

    void presented(Instant now, Duration duration) noexcept {
        const auto delay = frame_time(duration);
        // Keep the cadence for small delays, but avoid a burst after a stall.
        const auto base = due(now) && now - *deadline_ <= delay ? *deadline_ : now;
        deadline_ = base.checked_add(delay);
        remaining_ = None();
    }

    void reset() noexcept {
        deadline_ = None();
        remaining_ = None();
    }
};
// Each cursor samples the original timeline. A long presentation can cover later source frames.
class ImageFrameRate {
    Duration covered_ {};

  public:
    auto select(Duration duration, u32 max_fps) noexcept -> Option<Duration> {
        const auto source = ImagePlaybackClock::frame_time(duration);
        if (covered_ >= source) {
            covered_ = covered_ - source;
            return None();
        }
        const auto remaining = source - covered_;
        const auto minimum = max_fps == u32() ? Duration {}
                                              : Duration::from_nanos(u64(1'000'000'000).div_ceil(u64(max_fps.to_primitive())));
        const auto hold = rstd::cmp::max(remaining, minimum);
        covered_ = hold - remaining;
        return Some(Duration(hold));
    }
};
} // namespace vui
#endif
