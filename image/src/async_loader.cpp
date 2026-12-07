module vui.image;
import :async_loader;
import :loader;
import :reader;

using namespace rstd::prelude;
using rstd::alloc::SharedAllocator;
using rstd::async::RuntimeHandle;
using rstd::async::coro;
using rstd::bytes::Bytes;
using rstd::collections::HashMap;
using rstd::io::ReadRange;
using rstd::sync::Arc;
using rstd::sync::Mutex;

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

auto AsyncImageInput::decode(const ImageDecodeSpec &spec) const -> Result<DecodedImage, ImageReadError> {
    if (bytes_)
        return ImageReader::decode_frame(bytes_->clone(), spec);
    if (range_)
        return ImageReader::decode_frame(range_->clone(), spec);
    return Err(ImageReadError { ImageReadStage::InvalidInput });
}

auto AsyncImageSample::stamp() const -> AsyncImageStamp {
    return { status, image ? image->id() : resident ? resident->image.id()
                                                    : 0,
             resident ? resident->ticket : 0 };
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
    try {
        if (!cancel.cancelled()) {
            auto opened = co_await (*source->open)(cancel.clone());
            if (opened.is_ok() && !cancel.cancelled())
                input = Some(rstd::move(opened).unwrap());
        }
    } catch (...) {
    }
    inbox->publish({ .key = rstd::move(key), .id = id, .input = rstd::move(input) });
}

auto decode_image(Arc<Inbox> inbox, RuntimeHandle runtime, ImageKey key, Serial id,
                  Arc<AsyncImageInput> input, ImageDecodeSpec spec, AsyncImageCancellation cancel) -> coro<void> {
    Option<DecodedImage> image;
    if (!cancel.cancelled()) {
        auto pending = runtime.spawn_blocking([input = rstd::move(input), spec, cancel = cancel.clone()]() -> Option<DecodedImage> {
            if (cancel.cancelled())
                return None();
            auto result = input->decode(spec);
            if (result.is_err() || cancel.cancelled())
                return None();
            return Some(rstd::move(result).unwrap());
        });
        if (pending.is_ok()) {
            auto result = co_await rstd::move(pending).unwrap();
            if (result.is_ok() && !cancel.cancelled())
                image = rstd::move(result).unwrap();
        }
    }
    inbox->publish({ .key = rstd::move(key), .id = id, .decoded = rstd::move(image) });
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
};

struct Entry {
    ImageVector<Observation> observations { image_vector<Observation>() };
    ImageVector<Variant> variants { image_vector<Variant>() };
    ImageVector<AsyncImageRequest> failed { image_vector<AsyncImageRequest>() };
    Option<Arc<AsyncImageSource>> source;
    Option<Arc<AsyncImageInput>> input;
    Option<ImageJob> job;
    Serial touch {};
    Index width {}, height {};
    unsigned fetching {};
    bool open_failed {};

    auto failed_request(const AsyncImageRequest &request) const -> bool {
        for (const auto &previous : failed.as_slice())
            if (same_request(previous, request, width, height))
                return true;
        return false;
    }
};

struct RetainedImage {};

struct LoaderState {
    using Sources = HashMap<ImageKey, Entry, rstd::hash::RandomState,
                            ::alloc::collections::DefaultHashEqual<ImageKey>, SharedAllocator>;
    Sources sources { Sources::make_in(image_allocator(ImageMemoryKind::Control)) };
    ImageCache<ImageData> retained;
    unsigned working {};
    bool dirty {};

    explicit LoaderState(Serial retained_bytes) : retained({ usize::MAX, retained_bytes }) {}

    auto pixels(const Variant &variant) const -> Option<ref<ImageData>> {
        if (variant.active)
            return Some(ref<ImageData>::from_ref(*variant.active));
        return retained.peek(variant.cache_key);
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
        if (auto selected = best(entry, request)) {
            const auto &variant = entry.variants[*selected];
            if (auto image = pixels(variant))
                return { AsyncImageState::Ready, Some(ImageData(**image)), None() };
            return { AsyncImageState::Ready, None(), variant.resident };
        }
        return { entry.open_failed || entry.failed_request(request) ? AsyncImageState::Failed : AsyncImageState::Pending };
    }

    auto pending(const Entry &entry) const -> Option<AsyncImageRequest> {
        Option<AsyncImageRequest> next;
        for (const auto &item : entry.observations.as_slice()) {
            if (!item.fetch || entry.failed_request(item.request))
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
                if (variant.pinned && !variant.active)
                    variant.active = retained.take(variant.cache_key);
        }
    }

    void retain_idle_pixels() {
        for (auto [_, entry] : sources.iter_mut()) {
            for (auto &variant : entry->variants) {
                if (variant.pinned || !variant.active)
                    continue;
                const auto cost = variant.active->byte_size();
                (void)retained.insert(variant.cache_key.clone(), variant.active.take().unwrap(), cost);
            }
        }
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
            for (const auto &variant : entry.variants.as_slice())
                (void)retained.take(variant.cache_key);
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
        --working;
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
                entry.open_failed = true;
            return;
        }
        if (!result.decoded) {
            entry.failed.push(job.decode.take().unwrap());
            return;
        }
        auto &decoded = *result.decoded;
        entry.width = decoded.intrinsic_width;
        entry.height = decoded.intrinsic_height;
        const auto scale = requested_scale(*job.decode, entry.width, entry.height);
        const auto density = decoded.image.density();
        auto image = decoded.image.with_gpu_retention();
        ImageResidentRequest resident { image.resident_ref(), new_session() };
        for (auto &variant : entry.variants) {
            if (variant.density != density || variant.scale != scale)
                continue;
            (void)retained.take(variant.cache_key);
            variant.active = Some(rstd::move(image));
            variant.resident = Some(rstd::move(resident));
            return;
        }
        entry.variants.push({ ImageKey::make<RetainedImage>(String {}, { new_session() }), scale, density, Some(rstd::move(image)), Some(rstd::move(resident)) });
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

    AsyncImageLoaderState(RuntimeHandle runtime, Arc<rstd::dyn<Fn<void()>>> wake, AsyncImageLoaderOptions options)
        : runtime(rstd::move(runtime)),
          inbox(Arc<Inbox>::make_in(image_allocator(ImageMemoryKind::Control), rstd::move(wake))),
          local(LoaderState(options.retained_bytes)),
          max_sources(options.max_sources),
          concurrency(options.concurrency) {}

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

    void start(LoaderState &state, const ImageKey &key, Entry &entry, AsyncImageRequest request) const {
        const auto id = new_session();
        auto allocated = AsyncImageCancellation::try_make();
        if (!allocated) {
            if (entry.input)
                entry.failed.push(rstd::move(request));
            else
                entry.open_failed = true;
            return;
        }
        auto cancel = allocated.take().unwrap();
        if (entry.input) {
            const auto spec = decode_spec(**entry.source, request);
            (void)runtime.spawn_with([inbox = inbox.clone(), runtime = runtime.clone(), key = key.clone(), id, input = (*entry.input).clone(), spec, cancel = cancel.clone()]() mutable {
                return decode_image(rstd::move(inbox), rstd::move(runtime), rstd::move(key), id, rstd::move(input), spec, rstd::move(cancel));
            });
            entry.job = Some(ImageJob { id, Some(request), rstd::move(cancel) });
        } else {
            (void)runtime.spawn_with([inbox = inbox.clone(), key = key.clone(), id, source = (*entry.source).clone(), cancel = cancel.clone()]() mutable {
                return open_image(rstd::move(inbox), rstd::move(key), id, rstd::move(source), rstd::move(cancel));
            });
            entry.job = Some(ImageJob { id, None(), rstd::move(cancel) });
        }
        ++state.working;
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
                entry->open_failed = false;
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
                if (state->working >= concurrency)
                    break;
                if (!entry->source || entry->job || entry->open_failed)
                    continue;
                if (auto request = state->pending(*entry))
                    start(*state, *key, *entry, *request);
            }
            state->collect_changes(notifications);
        }
        notify(notifications);
    }
};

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
                                                 rstd::move(runtime), rstd::move(wake), options)) {}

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
            if (!entry.source)
                entry.source = Some(Arc<AsyncImageSource>::make_in(image_allocator(ImageMemoryKind::Control),
                                                                   source.take().unwrap()));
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

void AsyncImageLoader::observe_resident(slice<ImageResidentResult> results) {
    auto notifications = image_vector<Arc<Changed>>();
    bool changed {};
    {
        auto state = state_->local.lock().unwrap();
        for (const auto &result : results) {
            if (result.bound)
                continue;
            for (auto [_, entry] : state->sources.iter_mut()) {
                for (auto &variant : entry->variants) {
                    if (variant.resident && variant.resident->ticket == result.ticket &&
                        variant.resident->image.id() == result.image_id && !state->pixels(variant)) {
                        variant.resident = None();
                        changed = true;
                    }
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
        (*state_->inbox->wake)();
}

auto AsyncImageLoader::stats() const -> ImageLoaderStats {
    return state_->local.lock().unwrap()->retained.stats();
}
} // namespace vui
