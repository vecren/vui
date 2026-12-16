module vui;
import :image.loader;
import :image.reader;

using namespace rstd::prelude;
using rstd::collections::HashMap;
using rstd::alloc::SharedAllocator;
using rstd::sync::Arc;
using rstd::sync::Mutex;

namespace vui {
ImageKey::ImageKey(rstd::any::TypeId provider, rstd::bytes::Bytes source, Variants variants)
    : provider_(provider), source_(rstd::move(source)), variants_(rstd::move(variants)) {}

auto ImageKey::clone() const -> ImageKey { return { provider_, source_.clone(), variants_.clone() }; }

auto ImageKey::operator==(const ImageKey &other) const noexcept -> bool {
    return provider_ == other.provider_ && source() == other.source() && variants() == other.variants();
}

namespace {
auto load_failed(ImageReadError error) -> ImageLoadResult {
    return Err(Arc<ImageReadError>::make_in(image_allocator(ImageMemoryKind::Control), rstd::move(error)));
}

auto load_image(ref<rstd::dyn<ImageProvider>> provider, const ImageKey &key) -> ImageLoadResult {
    auto image = provider->load(key);
    if (image.is_err())
        return load_failed(rstd::move(image).unwrap_err());
    if (!image->valid())
        return load_failed({ ImageReadStage::Pixels, {}, Some(ImageError::InvalidValue) });
    if (!image->concurrent_read())
        return load_failed({ ImageReadStage::Unsupported });
    return Ok(rstd::move(image).unwrap());
}
} // namespace

struct ImageLoader::State {
    struct Pending {
#if defined(__wasm32__) && __is_target_os(unknown)
        // A synchronous provider on the browser thread can only encounter itself.
        auto wait() const -> ImageLoadResult { return load_failed({ ImageReadStage::InvalidInput }); }
        void store(const ImageLoadResult &) const {}
        void notify() const {}
#else
        const rstd::thread::ThreadId owner { rstd::thread::current_id() };
        Mutex<Option<ImageLoadResult>> result;
        mutable rstd::sync::Condvar ready;

        static auto share(const ImageLoadResult &value) -> ImageLoadResult {
            if (value.is_ok())
                return Ok(ImageData(*value));
            return Err(value.as_ref().unwrap_err().clone());
        }

        auto wait() const -> ImageLoadResult {
            if (owner == rstd::thread::current_id())
                return load_failed({ ImageReadStage::InvalidInput });
            auto outcome = result.lock().unwrap();
            ready.wait_while(outcome, [](const auto &value) {
                return value.is_none();
            });
            return share(**outcome);
        }
        void store(const ImageLoadResult &value) const { result.lock().unwrap()->insert(share(value)); }
        void notify() const { ready.notify_all(); }
#endif
    };

    struct Cache {
        using PendingLoads = HashMap<ImageKey, Arc<Pending>, rstd::hash::RandomState,
                                     ::alloc::collections::DefaultHashEqual<ImageKey>, SharedAllocator>;
        ImageCache<ImageData> completed;
        PendingLoads pending;

        explicit Cache(ImageLoaderLimits options)
            : completed(options), pending(PendingLoads::make_in(image_allocator(ImageMemoryKind::Control))) {}
    };

    Mutex<Cache> cache;

    explicit State(ImageLoaderLimits options) : cache(options) {}

    void publish(const ImageKey &key, const Pending &load, const ImageLoadResult &result) const {
        Vec<ImageData, SharedAllocator> evicted { image_allocator(ImageMemoryKind::Control) };
        {
            auto stored = cache.lock().unwrap();
            if (result.is_ok() && stored->completed.can_store(result->byte_size()))
                stored->completed.insert(key.clone(), ImageData(*result), result->byte_size(), &evicted);
            load.store(result);
            stored->pending.remove(key);
        }
        load.notify();
    }
};

ImageLoader::ImageLoader(ImageLoaderLimits limits)
    : state_(Storage::make_in(image_allocator(ImageMemoryKind::Control), limits)) {}
ImageLoader::~ImageLoader() = default;

auto default_image_loader() -> const ImageLoader & {
    static const ImageLoader loader;
    return loader;
}

auto ImageLoader::stats() const -> ImageLoaderStats {
    auto cache = state_->cache.lock().unwrap();
    return cache->completed.stats();
}

auto ImageLoader::resolve(ref<rstd::dyn<ImageProvider>> provider, const ImageConfiguration &configuration) const
    -> ImageLoadResult {
    auto resolved = provider->obtain_key(configuration);
    if (resolved.is_err())
        return load_failed(rstd::move(resolved).unwrap_err());
    auto key = rstd::move(resolved).unwrap();

    bool leader {};
    Option<Arc<State::Pending>> load;
    {
        auto state = state_->cache.lock().unwrap();
        if (auto cached = state->completed.get(key))
            return Ok(ImageData(**cached));
        if (auto pending = state->pending.get(key)) {
            load = Some((*pending)->clone());
        } else {
            load = Some(Arc<State::Pending>::make_in(image_allocator(ImageMemoryKind::Control)));
            state->pending.insert(key.clone(), load->clone());
            leader = true;
        }
    }
    auto pending = rstd::move(load).unwrap();
    if (!leader)
        return pending->wait();

    try {
        auto result = load_image(provider, key);
        state_->publish(key, *pending, result);
        return result;
    } catch (...) {
        state_->publish(key, *pending, load_failed({ ImageReadStage::Cancelled }));
        throw;
    }
}
} // namespace vui
