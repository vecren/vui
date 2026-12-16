module vui;
#if !(defined(__wasm32__) && __is_target_os(unknown))
import :image.animation;
import :image.async_loader;
import :image.loader;
import :image.reader;

using namespace rstd::prelude;
using rstd::alloc::SharedAllocator;
using rstd::async::OwnedSemaphorePermit;
using rstd::async::RuntimeHandle;
using rstd::async::Semaphore;
using rstd::async::coro;
using rstd::bytes::Bytes;
using rstd::collections::HashMap;
using rstd::io::ReadRange;
using rstd::sync::Arc;
using rstd::sync::Mutex;
using rstd::sync::Weak;

namespace vui {
namespace {
template <class T>
using ImageVector = Vec<T, SharedAllocator>;

template <class T>
auto image_vector() -> ImageVector<T> {
    return ImageVector<T>(image_allocator(ImageMemoryKind::Control));
}

using Action = Box<rstd::dyn<Fn<void()>>>;

struct Scale {
    Index numerator { 1 }, denominator { 1 };

    auto operator<=>(Scale other) const {
        return (Serial(numerator) * other.denominator) <=> (Serial(other.numerator) * denominator);
    }

    auto operator==(Scale other) const -> bool {
        return Serial(numerator) * other.denominator == Serial(other.numerator) * denominator;
    }
};

auto usable(const AsyncImageRequest &request) -> bool {
    const auto density = request.configuration.density;
    return finite(density) && density > 0 &&
           (request.fit == ImageFit::Contain || request.fit == ImageFit::Cover || request.fit == ImageFit::Fill);
}

auto covers_bounds(const AsyncImageRequest &request) -> bool {
    return request.fit != ImageFit::Contain && request.configuration.pixel_width && request.configuration.pixel_height;
}

auto requested_scale(const AsyncImageRequest &request, Index width, Index height) -> Scale {
    if (!width || !height)
        return {};
    const auto &size = request.configuration;
    const Scale horizontal { size.pixel_width ? size.pixel_width : width, width };
    const Scale vertical { size.pixel_height ? size.pixel_height : height, height };
    const auto chosen = covers_bounds(request) ? rstd::cmp::max(horizontal, vertical)
                                               : rstd::cmp::min(horizontal, vertical);
    return rstd::cmp::min(chosen, Scale {});
}

auto decode_spec(const AsyncImageSource &source, const AsyncImageRequest &request) -> ImageDecodeSpec {
    ImageDecodeSpec spec { .options = source.options, .allow_gif_first_frame = source.allow_gif_first_frame };
    spec.options.density = request.configuration.density;
    if (covers_bounds(request)) {
        spec.cover = Some(ImageCoverTarget { request.configuration.pixel_width, request.configuration.pixel_height });
    } else {
        spec.max_width = request.configuration.pixel_width;
        spec.max_height = request.configuration.pixel_height;
    }
    return spec;
}

auto same_request(const AsyncImageRequest &a, const AsyncImageRequest &b, Index width, Index height) -> bool {
    if (a.configuration.density != b.configuration.density)
        return false;
    if (width && height)
        return requested_scale(a, width, height) == requested_scale(b, width, height);
    return a.fit == b.fit && a.configuration.pixel_width == b.configuration.pixel_width &&
           a.configuration.pixel_height == b.configuration.pixel_height;
}

auto earlier(const AsyncImageRequest &a, const AsyncImageRequest &b, Index width, Index height) -> bool {
    if (width && height)
        return requested_scale(a, width, height) < requested_scale(b, width, height);
    const auto area = [](const ImageConfiguration &size) {
        const auto width = size.pixel_width ? size.pixel_width : ~Index {};
        const auto height = size.pixel_height ? size.pixel_height : ~Index {};
        return Serial(width) * height;
    };
    return area(a.configuration) < area(b.configuration);
}
} // namespace

AsyncImageInput::AsyncImageInput(Bytes bytes) : bytes_(Some(rstd::move(bytes))) {}
AsyncImageInput::AsyncImageInput(ReadRange range) : range_(Some(rstd::move(range))) {}

auto AsyncImageInput::clone() const -> AsyncImageInput {
    if (bytes_)
        return AsyncImageInput(bytes_->clone());
    if (range_)
        return AsyncImageInput(range_->clone());
    return AsyncImageInput();
}

auto AsyncImageInput::decode(const ImageDecodeSpec &spec, SharedAllocator working) const
    -> Result<DecodedImage, ImageReadError> {
    if (bytes_)
        return ImageReader::decode_frame(bytes_->clone(), spec, rstd::move(working));
    if (range_)
        return ImageReader::decode_frame(range_->clone(), spec, rstd::move(working));
    return Err(ImageReadError { ImageReadStage::InvalidInput });
}

auto AsyncImageInput::open_animation(const ImageDecodeSpec &spec, SharedAllocator working,
                                     ImageAnimationLoop loop, ImageAnimationCache cache) const
    -> Result<ImageAnimation, ImageReadError> {
    if (bytes_)
        return ImageAnimation::open(bytes_->clone(), spec, rstd::move(working), loop, rstd::move(cache));
    if (range_)
        return ImageAnimation::open(range_->clone(), spec, rstd::move(working), loop, rstd::move(cache));
    return Err(ImageReadError { ImageReadStage::InvalidInput });
}

auto AsyncImageSample::stamp() const -> AsyncImageStamp {
    return { status, image ? image->id() : resident ? resident->image.id()
                                                    : 0,
             resident ? resident->ticket : 0,
             error,
             sufficient,
             resident_bound };
}

struct AsyncImageCancellation::State {
    struct Callbacks {
        bool canceled {};
        ImageVector<Action> actions { image_vector<Action>() };
    };
    Mutex<Callbacks> callbacks;
};

AsyncImageCancellation::AsyncImageCancellation(Arc<State> state) : state_(rstd::move(state)) {}
AsyncImageCancellation::AsyncImageCancellation(AsyncImageCancellation &&) noexcept = default;
auto AsyncImageCancellation::operator=(AsyncImageCancellation &&) noexcept -> AsyncImageCancellation & = default;
AsyncImageCancellation::~AsyncImageCancellation() = default;

auto AsyncImageCancellation::try_make() -> Option<AsyncImageCancellation> {
    auto state = Arc<State>::try_make_in(image_allocator(ImageMemoryKind::Control));
    if (!state.is_ok())
        return None();
    return Some(AsyncImageCancellation(rstd::move(state).unwrap()));
}

auto AsyncImageCancellation::clone() const -> AsyncImageCancellation {
    return AsyncImageCancellation(state_.clone());
}

auto AsyncImageCancellation::cancelled() const -> bool {
    return state_->callbacks.lock().unwrap()->canceled;
}

void AsyncImageCancellation::on_cancel(Action action) const {
    {
        auto callbacks = state_->callbacks.lock().unwrap();
        if (!callbacks->canceled) {
            callbacks->actions.push(rstd::move(action));
            return;
        }
    }
    (*action)();
}

void AsyncImageCancellation::cancel() const {
    auto actions = [&] {
        auto callbacks = state_->callbacks.lock().unwrap();
        callbacks->canceled = true;
        return rstd::exchange(callbacks->actions, image_vector<Action>());
    }();
    for (const auto &action : actions.as_slice())
        (*action)();
}

namespace {
struct Completion {
    ImageKey key;
    Serial id;
    Option<AsyncImageInput> input;
    Option<DecodedImage> decoded;
    Option<ImageReadStage> error;
    bool decoding {};
};

struct Inbox {
    Mutex<ImageVector<Completion>> completed { image_vector<Completion>() };
    Arc<rstd::dyn<Fn<void()>>> wake;

    explicit Inbox(Arc<rstd::dyn<Fn<void()>>> action) : wake(rstd::move(action)) {}

    void publish(Completion result) const {
        {
            auto pending = completed.lock().unwrap();
            pending->push(rstd::move(result));
        }
        (*wake)();
    }

    auto take() const -> ImageVector<Completion> {
        auto pending = completed.lock().unwrap();
        return rstd::exchange(*pending, image_vector<Completion>());
    }
};

auto open_image(Arc<Inbox> inbox, ImageKey key, Serial id, Arc<AsyncImageSource> source,
                AsyncImageCancellation cancel) -> coro<void> {
    Option<AsyncImageInput> input;
    auto error = ImageReadStage::Io;
    try {
        if (!cancel.cancelled()) {
            auto opened = co_await (*source->open)(cancel.clone());
            if (opened.is_err())
                error = opened.unwrap_err().stage;
            else if (!cancel.cancelled())
                input = Some(rstd::move(opened).unwrap());
        }
    } catch (...) {
    }
    if (cancel.cancelled())
        error = ImageReadStage::Cancelled;
    auto failure = input ? None<ImageReadStage>() : Some(error);
    inbox->publish({ .key = rstd::move(key), .id = id, .input = rstd::move(input), .error = failure });
}

auto acquire_decode_slot(const Semaphore &slots, const AsyncImageCancellation &cancel)
    -> coro<Result<OwnedSemaphorePermit, ImageReadStage>> {
    auto immediate = slots.try_acquire_owned();
    if (immediate.is_ok())
        co_return Ok(rstd::move(immediate).unwrap());
    auto stop = rstd::async::Notify::make();
    if (stop.is_err())
        co_return Err(ImageReadStage::Limit);
    cancel.on_cancel(Action::make([notify = stop->notifier()] {
        (void)notify.notify();
    }));
    auto competing = co_await rstd::async::select(stop->notified(), slots.acquire_owned());
    if (competing.is_left() || cancel.cancelled())
        co_return Err(ImageReadStage::Cancelled);
    auto acquired = rstd::move(competing).unwrap_right();
    if (acquired.is_err())
        co_return Err(ImageReadStage::Cancelled);
    co_return Ok(rstd::move(acquired).unwrap());
}

auto decode_image(Arc<Inbox> inbox, RuntimeHandle runtime, ImageKey key, Serial id,
                  Arc<AsyncImageInput> input, Arc<AsyncImageSource> source, ImageDecodeSpec spec,
                  SharedAllocator working, Option<Arc<Semaphore>> decode_slots,
                  AsyncImageCancellation cancel) -> coro<void> {
    Option<DecodedImage> image;
    Option<ImageReadStage> error;
    Option<OwnedSemaphorePermit> permit;
    if (decode_slots && !cancel.cancelled()) {
        auto admission = co_await acquire_decode_slot(**decode_slots, cancel);
        if (admission.is_err())
            error = Some(admission.unwrap_err());
        else
            permit = Some(rstd::move(admission).unwrap());
    }
    if (!error && !cancel.cancelled()) {
        auto pending = runtime.spawn_blocking([input = rstd::move(input), source = rstd::move(source), spec, working = rstd::move(working), cancel = cancel.clone(), permit = rstd::move(permit)]() mutable -> Result<DecodedImage, ImageReadStage> {
            [[maybe_unused]] auto occupied = permit.take();
            if (cancel.cancelled())
                return Err(ImageReadStage::Cancelled);
            AsyncImageCacheLookup cached;
            if (source->lookup) {
                cached = (**source->lookup)(spec, working.clone());
                if (cancel.cancelled())
                    return Err(ImageReadStage::Cancelled);
            }
            auto decoded = cached.hit.take();
            const bool miss = !decoded;
            if (miss) {
                auto result = source->decode
                                  ? (**source->decode)(*input, spec, rstd::move(working), cancel)
                                  : input->decode(spec, rstd::move(working));
                if (cancel.cancelled())
                    return Err(ImageReadStage::Cancelled);
                if (result.is_err())
                    return Err(result.unwrap_err().stage);
                decoded = Some(rstd::move(result).unwrap());
            }
            if (source->validate) {
                auto checked = (**source->validate)();
                if (checked.is_err())
                    return Err(checked.unwrap_err().stage);
            }
            if (miss && cached.store && !cancel.cancelled())
                (**cached.store)(*decoded);
            if (source->compress_texture && !cancel.cancelled())
                decoded->compress_texture();
            return Ok(decoded.take().unwrap());
        });
        if (pending.is_ok()) {
            auto result = co_await rstd::move(pending).unwrap();
            if (result.is_err())
                error = Some(ImageReadStage::Io);
            else if (result->is_err())
                error = Some(result->unwrap_err());
            else
                image = Some(rstd::move(result).unwrap().unwrap());
        } else
            error = Some(ImageReadStage::Limit);
    }
    if (cancel.cancelled()) {
        image = None();
        error = Some(ImageReadStage::Cancelled);
    }
    inbox->publish({ .key = rstd::move(key), .id = id, .decoded = rstd::move(image), .error = error, .decoding = true });
}

struct ImageJob {
    Serial id;
    Option<AsyncImageRequest> decode;
    AsyncImageCancellation cancel;
};

struct Changed {
    Action invoke;
};

struct Observation {
    Serial id;
    AsyncImageRequest request;
    bool fetch;
    AsyncImageStamp seen;
    Arc<Changed> changed;
};

struct Variant {
    ImageKey cache_key;
    Scale scale;
    Scalar density;
    Option<ImageData> active;
    Option<ImageResidentRequest> resident;
    bool pinned {};
    bool resident_bound {};
};

struct FailedDecode {
    AsyncImageRequest request;
    ImageReadStage error;
};

struct AnimationVariant {
    ImageDecodeSpec spec;
    ImageKey cache_key;
};

struct RetainedAnimation {
    ImageVector<DecodedAnimationFrame> frames { image_vector<DecodedAnimationFrame>() };
    Serial bytes {}, writer {};
    // Only EOF can establish that the retained sequence is complete.
    Option<u32> loops;
};

enum class Retention { Still,
                       Animation };
using Retained = rstd::Choice<rstd::choice_case<Retention::Still, ImageData>,
                              rstd::choice_case<Retention::Animation, RetainedAnimation>>;

struct Entry {
    ImageVector<Observation> observations { image_vector<Observation>() };
    ImageVector<Variant> variants { image_vector<Variant>() };
    ImageVector<AnimationVariant> animations { image_vector<AnimationVariant>() };
    Serial animation_generation {};
    ImageVector<FailedDecode> failed { image_vector<FailedDecode>() };
    Option<Arc<AsyncImageSource>> source;
    Option<Arc<AsyncImageInput>> input;
    Option<ImageJob> job;
    Serial touch {};
    Index width {}, height {};
    unsigned fetching {};
    Option<ImageReadStage> open_error;
    bool retain_cpu { true };
    bool retain_gpu { true };
    bool retain_animation_gpu { true };

    auto decode_error(const AsyncImageRequest &request) const -> Option<ImageReadStage> {
        for (const auto &previous : failed.as_slice())
            if (same_request(previous.request, request, width, height))
                return Some(ImageReadStage(previous.error));
        return None();
    }
};

struct RetainedImage {};

struct LoaderState {
    using Sources = HashMap<ImageKey, Entry, rstd::hash::RandomState,
                            ::alloc::collections::DefaultHashEqual<ImageKey>, SharedAllocator>;
    Sources sources { Sources::make_in(image_allocator(ImageMemoryKind::Control)) };
    ImageCache<Retained> retained;
    unsigned opening {}, decoding {};
    bool dirty {};
    Serial surface_generation {};

    explicit LoaderState(Serial retained_bytes) : retained({ usize::MAX, retained_bytes }) {}

    auto pixels(const Variant &variant) const -> Option<ref<ImageData>> {
        if (variant.active)
            return Some(ref<ImageData>::from_ref(*variant.active));
        auto stored = retained.peek(variant.cache_key);
        if (!stored)
            return None();
        return Some(ref<ImageData>::from_ref((**stored).as<Retention::Still>()));
    }

    auto best(const Entry &entry, const AsyncImageRequest &request) const -> Option<usize> {
        const auto target = requested_scale(request, entry.width, entry.height);
        Option<usize> selected;
        for (usize index; index < entry.variants.len(); ++index) {
            const auto &variant = entry.variants[index];
            if (variant.density != request.configuration.density ||
                (!pixels(variant) && (request.pixels_only || !variant.resident)))
                continue;
            if (!selected) {
                selected = Some(index);
                continue;
            }
            const auto old = entry.variants[*selected].scale;
            if ((old < target && old < variant.scale) || (!(variant.scale < target) && variant.scale < old))
                selected = Some(index);
        }
        return selected;
    }

    auto sample(const Entry &entry, const AsyncImageRequest &request) const -> AsyncImageSample {
        const auto error = entry.open_error ? entry.open_error : entry.decode_error(request);
        if (auto selected = best(entry, request)) {
            const auto &variant = entry.variants[*selected];
            const bool sufficient = !(variant.scale < requested_scale(request, entry.width, entry.height));
            if (auto image = pixels(variant))
                return { AsyncImageState::Ready, Some(ImageData(**image)), None(), entry.width, entry.height, error, sufficient };
            return { AsyncImageState::Ready, None(), variant.resident, entry.width, entry.height, error, sufficient, variant.resident_bound };
        }
        return { .status = error ? AsyncImageState::Failed : AsyncImageState::Pending, .error = error };
    }

    auto pending(const Entry &entry) const -> Option<AsyncImageRequest> {
        Option<AsyncImageRequest> next;
        for (const auto &item : entry.observations.as_slice()) {
            if (!item.fetch || entry.decode_error(item.request))
                continue;
            const auto selected = best(entry, item.request);
            const auto target = requested_scale(item.request, entry.width, entry.height);
            if (selected && !(entry.variants[*selected].scale < target))
                continue;
            if (!next || earlier(item.request, *next, entry.width, entry.height))
                next = Some(AsyncImageRequest(item.request));
        }
        return next;
    }

    void pin_active_pixels() {
        for (auto [_, entry] : sources.iter_mut()) {
            for (auto &variant : entry->variants)
                variant.pinned = false;
            for (const auto &item : entry->observations.as_slice())
                if (auto selected = best(*entry, item.request))
                    entry->variants[*selected].pinned = true;
            for (auto &variant : entry->variants)
                if (variant.pinned && !variant.active) {
                    if (auto stored = retained.take(variant.cache_key))
                        variant.active = Some(rstd::move(stored->as<Retention::Still>()));
                }
        }
    }

    void retain_idle_pixels() {
        for (auto [_, entry] : sources.iter_mut()) {
            for (auto &variant : entry->variants) {
                if (variant.pinned || !variant.active)
                    continue;
                auto image = variant.active.take().unwrap();
                if (entry->retain_cpu) {
                    const auto cost = image.byte_size();
                    (void)retained.insert(variant.cache_key.clone(), Retained::with<Retention::Still>(rstd::move(image)), cost);
                }
            }
        }
    }

    void forget(const Entry &entry) {
        for (const auto &variant : entry.variants.as_slice())
            (void)retained.take(variant.cache_key);
        for (const auto &variant : entry.animations.as_slice())
            (void)retained.take(variant.cache_key);
    }

    void prune(usize max_sources) {
        for (auto [_, entry] : sources.iter_mut()) {
            entry->variants.retain([this](const Variant &variant) {
                return variant.resident.is_some() || pixels(variant).is_some();
            });
        }
        while (sources.len() > max_sources) {
            Option<ImageKey> oldest;
            Serial touch {};
            for (const auto [key, entry] : sources.iter()) {
                if (!entry->observations.is_empty() || entry->job || (oldest && entry->touch >= touch))
                    continue;
                oldest = Some(key->clone());
                touch = entry->touch;
            }
            if (!oldest)
                break;
            auto entry = sources.remove(*oldest).unwrap();
            forget(entry);
        }
    }

    void collect_changes(ImageVector<Arc<Changed>> &notifications) {
        for (auto [_, entry] : sources.iter_mut()) {
            for (auto &item : entry->observations) {
                auto now = sample(*entry, item.request).stamp();
                if (rstd::exchange(item.seen, now) != now)
                    notifications.push(item.changed.clone());
            }
        }
    }

    void finish(Completion result) {
        --(result.decoding ? decoding : opening);
        auto slot = sources.get_mut(result.key);
        if (!slot || !(**slot).job || (**slot).job->id != result.id)
            return;
        auto &entry = **slot;
        auto job = entry.job.take().unwrap();
        if (job.cancel.cancelled())
            return;
        if (!job.decode) {
            if (result.input)
                entry.input = Some(Arc<AsyncImageInput>::make_in(image_allocator(ImageMemoryKind::Control),
                                                                 result.input.take().unwrap()));
            else
                entry.open_error = result.error;
            return;
        }
        if (!result.decoded) {
            entry.failed.push({ job.decode.take().unwrap(), result.error.unwrap_or(ImageReadStage::Io) });
            return;
        }
        auto &decoded = *result.decoded;
        entry.width = decoded.intrinsic_width;
        entry.height = decoded.intrinsic_height;
        const auto scale = requested_scale(*job.decode, entry.width, entry.height);
        const auto density = decoded.image.density();
        auto image = decoded.image.with_gpu_retention(entry.retain_gpu);
        auto resident = entry.retain_gpu ? Some(ImageResidentRequest { image.resident_ref(), new_session() })
                                         : None<ImageResidentRequest>();
        for (auto &variant : entry.variants) {
            if (variant.density != density || variant.scale != scale)
                continue;
            (void)retained.take(variant.cache_key);
            variant.active = Some(rstd::move(image));
            variant.resident = rstd::move(resident);
            variant.resident_bound = false;
            return;
        }
        entry.variants.push({ ImageKey::make<RetainedImage>(String {}, { new_session() }), scale, density, Some(rstd::move(image)), rstd::move(resident) });
    }
};

void notify(const ImageVector<Arc<Changed>> &notifications) {
    for (const auto &changed : notifications.as_slice())
        (*changed->invoke)();
}
} // namespace

struct AsyncImageLoaderState {
    RuntimeHandle runtime;
    Arc<Inbox> inbox;
    Mutex<LoaderState> local;
    const usize max_sources;
    const unsigned concurrency;
    const unsigned opening_concurrency;
    SharedAllocator working_allocator;
    Option<Arc<Semaphore>> decode_slots;

    AsyncImageLoaderState(RuntimeHandle runtime, Arc<rstd::dyn<Fn<void()>>> wake, AsyncImageLoaderOptions options)
        : runtime(rstd::move(runtime)),
          inbox(Arc<Inbox>::make_in(image_allocator(ImageMemoryKind::Control), rstd::move(wake))),
          local(LoaderState(options.retained_bytes)),
          max_sources(options.max_sources),
          concurrency(options.concurrency),
          opening_concurrency(options.opening_concurrency),
          working_allocator(options.working_allocator.take().unwrap_or(image_allocator(ImageMemoryKind::Decode))),
          decode_slots(options.decode_slots.take()) {}

    auto sample(const ImageKey &key, const AsyncImageRequest &request) const -> AsyncImageSample {
        if (!usable(request))
            return {};
        auto state = local.lock().unwrap();
        if (const auto entry = state->sources.get(key))
            return state->sample(**entry, request);
        return { AsyncImageState::Pending };
    }

    void release(const ImageKey &key, Serial id) const {
        bool wake {};
        {
            auto state = local.lock().unwrap();
            auto slot = state->sources.get_mut(key);
            if (!slot)
                return;
            auto &entry = **slot;
            for (usize i {}; i < entry.observations.len(); ++i) {
                if (entry.observations[i].id != id)
                    continue;
                if (entry.observations.remove(i).fetch)
                    --entry.fetching;
                wake = !rstd::exchange(state->dirty, true);
                break;
            }
        }
        if (wake)
            (*inbox->wake)();
    }

    void reset() const {
        auto cancel = image_vector<AsyncImageCancellation>();
        {
            auto state = local.lock().unwrap();
            for (const auto [_, entry] : state->sources.iter())
                if (entry->job)
                    cancel.push(entry->job->cancel.clone());
            state->sources.clear();
            state->retained.clear();
            state->dirty = false;
        }
        for (const auto &job : cancel.as_slice())
            job.cancel();
    }

    void invalidate(const ImageKey &key) const {
        auto notifications = image_vector<Arc<Changed>>();
        Option<AsyncImageCancellation> stop;
        {
            auto state = local.lock().unwrap();
            auto removed = state->sources.remove(key);
            if (!removed)
                return;
            if (removed->job)
                stop = Some(removed->job->cancel.clone());
            state->forget(*removed);
            for (const auto &observer : removed->observations.as_slice())
                notifications.push(observer.changed.clone());
        }
        if (stop)
            stop->cancel();
        notify(notifications);
    }

    void start(LoaderState &state, const ImageKey &key, Entry &entry, AsyncImageRequest request) const {
        const auto id = new_session();
        auto allocated = AsyncImageCancellation::try_make();
        if (!allocated) {
            if (entry.input)
                entry.failed.push({ rstd::move(request), ImageReadStage::Limit });
            else
                entry.open_error = Some(ImageReadStage::Limit);
            return;
        }
        auto cancel = allocated.take().unwrap();
        if (entry.input) {
            const auto spec = decode_spec(**entry.source, request);
            (void)runtime.spawn_with(
                [inbox = inbox.clone(), runtime = runtime.clone(), key = key.clone(), id, input = (*entry.input).clone(), source = (*entry.source).clone(), spec, working = working_allocator.clone(), slots = decode_slots.clone(), cancel = cancel.clone()]() mutable {
                    return decode_image(rstd::move(inbox), rstd::move(runtime), rstd::move(key), id, rstd::move(input), rstd::move(source), spec, rstd::move(working), rstd::move(slots), rstd::move(cancel));
                });
            entry.job = Some(ImageJob { id, Some(request), rstd::move(cancel) });
            ++state.decoding;
        } else {
            (void)runtime.spawn_with(
                [inbox = inbox.clone(), key = key.clone(), id, source = (*entry.source).clone(), cancel = cancel.clone()]() mutable {
                    return open_image(rstd::move(inbox), rstd::move(key), id, rstd::move(source), rstd::move(cancel));
                });
            entry.job = Some(ImageJob { id, None(), rstd::move(cancel) });
            ++state.opening;
        }
    }

    void advance() const {
        auto completed = inbox->take();
        auto notifications = image_vector<Arc<Changed>>();
        auto cancel = image_vector<AsyncImageCancellation>();
        {
            auto state = local.lock().unwrap();
            if (!rstd::exchange(state->dirty, false) && completed.is_empty())
                return;
            // A composition commit can release one request and immediately watch another for the same source.
            for (auto [_, entry] : state->sources.iter_mut()) {
                if (entry->fetching || !entry->source)
                    continue;
                if (entry->job)
                    cancel.push(entry->job->cancel.clone());
                entry->source = None();
                entry->input = None();
                entry->open_error = None();
                entry->failed.clear();
            }
        }
        for (const auto &job : cancel.as_slice())
            job.cancel();
        {
            auto state = local.lock().unwrap();
            for (auto &item : completed)
                state->finish(rstd::move(item));
            state->pin_active_pixels();
            state->retain_idle_pixels();
            state->prune(max_sources);
            for (auto [key, entry] : state->sources.iter_mut()) {
                if (!opening_concurrency && state->opening + state->decoding >= concurrency)
                    break;
                if (!entry->source || entry->job || entry->open_error)
                    continue;
                if (opening_concurrency &&
                    (entry->input ? state->decoding >= concurrency : state->opening >= opening_concurrency))
                    continue;
                if (auto request = state->pending(*entry))
                    start(*state, *key, *entry, *request);
            }
            state->collect_changes(notifications);
        }
        notify(notifications);
    }
};

struct ImageAnimationCache::State {
    Weak<AsyncImageLoaderState> owner;
    ImageKey source;
    Serial generation;
    ImageDecodeSpec spec;
    Serial writer { new_session() };
    Serial oversized_at {};
    bool collecting {};
    bool retain_gpu {};

    State(Weak<AsyncImageLoaderState> owner, ImageKey key, Serial generation, bool retain_gpu)
        : owner(rstd::move(owner)), source(rstd::move(key)), generation(generation), retain_gpu(retain_gpu) {}

    auto slot(LoaderState &local, bool create = false) const -> const ImageKey * {
        auto found = local.sources.get_mut(source);
        if (!found || (*found)->animation_generation != generation)
            return nullptr;
        auto &variants = (*found)->animations;
        for (const auto &variant : variants)
            if (variant.spec == spec)
                return &variant.cache_key;
        if (!create)
            return nullptr;
        variants.retain([&](const AnimationVariant &variant) {
            return local.retained.peek(variant.cache_key).is_some();
        });
        variants.push({ spec, ImageKey::make<RetainedAnimation>(String {}, { new_session() }) });
        return &variants[variants.len() - usize(1)].cache_key;
    }

    ~State() {
        if (!collecting)
            return;
        if (auto live = owner.upgrade()) {
            auto local = live->local.lock().unwrap();
            if (auto key = slot(*local)) {
                auto entry = local->retained.peek(*key);
                if (entry && (**entry).as<Retention::Animation>().writer == writer)
                    (void)local->retained.take(*key);
            }
        }
    }
};

ImageAnimationCache::ImageAnimationCache() = default;
ImageAnimationCache::ImageAnimationCache(Storage state) : state_(Some(rstd::move(state))) {}
ImageAnimationCache::ImageAnimationCache(ImageAnimationCache &&) noexcept = default;
auto ImageAnimationCache::operator=(ImageAnimationCache &&) noexcept -> ImageAnimationCache & = default;
ImageAnimationCache::~ImageAnimationCache() = default;

auto AsyncImageLoader::animation_cache(const ImageKey &key) -> ImageAnimationCache {
    auto local = state_->local.lock().unwrap();
    const auto touch = new_session();
    if (!local->sources.get(key)) {
        local->sources.insert(key.clone(), Entry { .touch = touch });
        // A standalone animation can run without a watch or an advance() call.
        if (local->sources.len() > state_->max_sources)
            local->prune(state_->max_sources);
    }
    auto found = local->sources.get_mut(key);
    if (!found || !(*found)->retain_cpu)
        return {};
    auto &entry = **found;
    entry.touch = touch;
    if (!entry.animation_generation)
        entry.animation_generation = touch;
    auto handle = ImageAnimationCache::Storage::try_make_in(image_allocator(ImageMemoryKind::Control),
                                                            state_.downgrade(), key.clone(), entry.animation_generation, entry.retain_animation_gpu);
    if (!handle)
        return {};
    return ImageAnimationCache(rstd::move(handle).unwrap());
}

auto ImageAnimationCache::bind(const ImageDecodeSpec &spec) -> bool {
    if (!state_)
        return false;
    auto &cursor = **state_;
    cursor.spec = spec;
    if (auto live = cursor.owner.upgrade()) {
        auto local = live->local.lock().unwrap();
        if (auto key = cursor.slot(*local)) {
            auto stored = local->retained.peek(*key);
            return stored && (**stored).as<Retention::Animation>().loops.is_some();
        }
    }
    return false;
}

auto ImageAnimationCache::frame(usize index, Option<u32> &end) -> Option<DecodedAnimationFrame> {
    if (!state_)
        return None();
    auto &cursor = **state_;
    auto live = cursor.owner.upgrade();
    if (!live)
        return None();
    auto local = live->local.lock().unwrap();
    auto key = cursor.slot(*local);
    if (!key)
        return None();
    auto stored = local->retained.get(*key);
    if (!stored)
        return None();
    const auto &sequence = (**stored).as<Retention::Animation>();
    if (!sequence.loops || index >= sequence.frames.len())
        return None();
    if (index + usize(1) == sequence.frames.len())
        end = sequence.loops;
    return Some(DecodedAnimationFrame(sequence.frames[index]));
}

void ImageAnimationCache::append(usize index, DecodedAnimationFrame &frame) {
    if (!state_)
        return;
    auto &cursor = **state_;
    if (index != usize() && !cursor.collecting)
        return;
    auto live = cursor.owner.upgrade();
    if (!live)
        return;
    if (cursor.spec.compress_texture) {
        // Avoid encoding every loop when the sequence cannot be retained.
        if (index == usize()) {
            auto local = live->local.lock().unwrap();
            if (local->retained.stats().limits.max_bytes <= cursor.oversized_at)
                return;
        }
        frame.frame.compress_texture();
    }
    auto local = live->local.lock().unwrap();
    auto &cache = local->retained;
    const auto limit = cache.stats().limits.max_bytes;
    if (limit <= cursor.oversized_at)
        return;
    auto key = cursor.slot(*local, index == usize());
    if (!key)
        return;
    RetainedAnimation sequence;
    if (auto stored = cache.peek(*key)) {
        const auto &previous = (**stored).as<Retention::Animation>();
        if (previous.writer != cursor.writer || previous.loops || previous.frames.len() != index)
            return;
        auto item = cache.take(*key).unwrap();
        sequence = rstd::move(item.as<Retention::Animation>());
    } else if (index != usize()) {
        cursor.collecting = false;
        return;
    }
    const auto cost = frame.frame.image.byte_size();
    if (cost > limit - sequence.bytes || sequence.frames.try_reserve(usize(1)).is_err()) {
        cursor.oversized_at = limit;
        cursor.collecting = false;
        return;
    }
    sequence.writer = cursor.writer;
    if (cursor.retain_gpu)
        frame.frame.image = frame.frame.image.with_gpu_retention();
    sequence.frames.push(DecodedAnimationFrame(frame));
    sequence.bytes += cost;
    const auto bytes = sequence.bytes;
    cursor.collecting = cache.insert(key->clone(), Retained::with<Retention::Animation>(rstd::move(sequence)), bytes);
}

void ImageAnimationCache::complete(usize count, u32 loops) {
    if (!state_ || !(*state_)->collecting)
        return;
    auto &cursor = **state_;
    cursor.collecting = false;
    auto live = cursor.owner.upgrade();
    if (!live)
        return;
    auto local = live->local.lock().unwrap();
    auto key = cursor.slot(*local);
    if (!key)
        return;
    auto stored = local->retained.peek(*key);
    if (!stored || (**stored).as<Retention::Animation>().writer != cursor.writer)
        return;
    auto item = local->retained.take(*key).unwrap();
    auto &sequence = item.as<Retention::Animation>();
    if (sequence.frames.len() != count)
        return;
    sequence.loops = Some(loops);
    const auto bytes = sequence.bytes;
    (void)local->retained.insert(key->clone(), rstd::move(item), bytes);
}

AsyncImageLease::AsyncImageLease(Weak<AsyncImageLoaderState> owner, ImageKey key, Serial id)
    : owner_(Some(rstd::move(owner))), key_(Some(rstd::move(key))), id_(id) {}

AsyncImageLease::AsyncImageLease(AsyncImageLease &&other) noexcept
    : owner_(other.owner_.take()), key_(other.key_.take()), id_(rstd::exchange(other.id_, Serial {})) {}

auto AsyncImageLease::operator=(AsyncImageLease &&other) noexcept -> AsyncImageLease & {
    if (this != &other) {
        reset();
        owner_ = other.owner_.take();
        key_ = other.key_.take();
        id_ = rstd::exchange(other.id_, Serial {});
    }
    return *this;
}

AsyncImageLease::~AsyncImageLease() { reset(); }

void AsyncImageLease::reset() {
    auto owner = owner_.take();
    auto key = key_.take();
    const auto id = rstd::exchange(id_, Serial {});
    if (owner && key)
        if (auto live = owner->upgrade())
            live->release(*key, id);
}

AsyncImageLoader::AsyncImageLoader(RuntimeHandle runtime, Arc<rstd::dyn<Fn<void()>>> wake,
                                   AsyncImageLoaderOptions options)
    : state_(Arc<AsyncImageLoaderState>::make_in(image_allocator(ImageMemoryKind::Control),
                                                 rstd::move(runtime), rstd::move(wake), rstd::move(options))) {}

AsyncImageLoader::~AsyncImageLoader() { state_->reset(); }

auto AsyncImageLoader::sample(const ImageKey &key, const AsyncImageRequest &request) const -> AsyncImageSample {
    return state_->sample(key, request);
}

auto AsyncImageLoader::watch(ImageKey key, AsyncImageRequest request, Option<AsyncImageSource> source,
                             AsyncImageStamp seen, Action changed) -> AsyncImageLease {
    if (!usable(request))
        return {};
    auto callback = Arc<Changed>::make_in(image_allocator(ImageMemoryKind::Control), Changed { rstd::move(changed) });
    const auto id = new_session();
    bool differs;
    bool wake;
    {
        auto state = state_->local.lock().unwrap();
        if (!state->sources.get(key))
            state->sources.insert(key.clone(), Entry {});
        auto &entry = **state->sources.get_mut(key);
        const bool fetch = bool(source);
        if (fetch) {
            ++entry.fetching;
            if (!entry.source) {
                entry.retain_cpu = source->retain_cpu;
                entry.retain_gpu = source->retain_gpu;
                entry.retain_animation_gpu = source->retain_animation_gpu.unwrap_or(source->retain_gpu);
                entry.source = Some(Arc<AsyncImageSource>::make_in(image_allocator(ImageMemoryKind::Control),
                                                                   source.take().unwrap()));
            }
        }
        entry.touch = id;
        const auto now = state->sample(entry, request).stamp();
        entry.observations.push({ id, request, fetch, now, callback.clone() });
        differs = now != seen;
        wake = !rstd::exchange(state->dirty, true);
    }
    if (differs)
        (*callback->invoke)();
    if (wake)
        (*state_->inbox->wake)();
    return AsyncImageLease(state_.downgrade(), rstd::move(key), id);
}

void AsyncImageLoader::advance() { state_->advance(); }
void AsyncImageLoader::invalidate(const ImageKey &key) { state_->invalidate(key); }
void AsyncImageLoader::reset() { state_->reset(); }

void AsyncImageLoader::set_retained_bytes(Serial bytes) {
    auto notifications = image_vector<Arc<Changed>>();
    {
        auto state = state_->local.lock().unwrap();
        if (state->retained.stats().limits.max_bytes == bytes)
            return;
        state->pin_active_pixels();
        state->retained.set_limits({ usize::MAX, bytes });
        state->retain_idle_pixels();
        state->collect_changes(notifications);
    }
    notify(notifications);
}

void AsyncImageLoader::set_surface_generation(Serial generation) {
    auto notifications = image_vector<Arc<Changed>>();
    {
        auto state = state_->local.lock().unwrap();
        if (rstd::exchange(state->surface_generation, generation) == generation)
            return;
        for (auto [_, entry] : state->sources.iter_mut()) {
            if (!entry->retain_gpu)
                continue;
            for (auto &variant : entry->variants) {
                variant.resident_bound = false;
                if (auto pixels = state->pixels(variant))
                    variant.resident = Some(ImageResidentRequest { (**pixels).resident_ref(), new_session() });
                else
                    variant.resident = None();
            }
        }
        state->dirty = true;
        state->collect_changes(notifications);
    }
    notify(notifications);
    (*state_->inbox->wake)();
}

namespace {
void observe_resident(const AsyncImageLoaderState &owner, Option<Serial> generation, slice<ImageResidentResult> results) {
    if (results.is_empty())
        return;
    auto notifications = image_vector<Arc<Changed>>();
    bool changed {};
    {
        auto state = owner.local.lock().unwrap();
        if (generation && *generation != state->surface_generation)
            return;
        using Reports = HashMap<Serial, const ImageResidentResult *, rstd::hash::RandomState, ::alloc::collections::DefaultHashEqual<Serial>, SharedAllocator>;
        auto reported = Reports::with_capacity_in(results.len(), image_allocator(ImageMemoryKind::Control));
        for (const auto &result : results)
            if (generation || !result.bound)
                reported.insert(result.ticket, &result);
        if (reported.is_empty())
            return;
        for (auto [_, entry] : state->sources.iter_mut()) {
            for (auto &variant : entry->variants) {
                if (!variant.resident)
                    continue;
                const auto found = reported.get(variant.resident->ticket);
                if (!found || (**found)->image_id != variant.resident->image.id())
                    continue;
                const bool bound = (**found)->bound;
                if (rstd::exchange(variant.resident_bound, bound) != bound)
                    changed = true;
                if (!bound && !state->pixels(variant)) {
                    variant.resident = None();
                    changed = true;
                }
            }
        }
        if (changed) {
            state->dirty = true;
            state->collect_changes(notifications);
        }
    }
    notify(notifications);
    if (changed)
        (*owner.inbox->wake)();
}
} // namespace

void AsyncImageLoader::observe_resident(Serial generation, slice<ImageResidentResult> results) {
    vui::observe_resident(*state_, Some(generation), results);
}

void AsyncImageLoader::observe_resident(slice<ImageResidentResult> results) {
    vui::observe_resident(*state_, None(), results);
}

auto AsyncImageLoader::stats() const -> ImageLoaderStats {
    return state_->local.lock().unwrap()->retained.stats();
}
} // namespace vui
#endif
