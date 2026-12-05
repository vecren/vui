module vui.image;
import :loader;
import :reader;

using namespace rstd::prelude;
using rstd::collections::HashMap;
using rstd::collections::LruMap;
using rstd::sync::Arc;
using rstd::sync::Condvar;
using rstd::sync::Mutex;

namespace vui {
ImageKey::ImageKey(rstd::any::TypeId provider, String source, Vec<Serial> variants)
    : provider_(provider), source_(rstd::move(source)), variants_(rstd::move(variants)) {}

auto ImageKey::clone() const -> ImageKey { return { provider_, source_.clone(), variants_.clone() }; }

auto ImageKey::operator==(const ImageKey &other) const -> bool {
    return provider_ == other.provider_ && source() == other.source() && variants() == other.variants();
}

namespace {
auto share(const ImageLoadResult &result) -> ImageLoadResult {
    if (result.is_ok())
        return Ok(ImageData(*result));
    return Err(result.as_ref().unwrap_err().clone());
}

auto load_failed(ImageReadError error) -> ImageLoadResult {
    return Err(Arc<ImageReadError>::make(rstd::move(error)));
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
        const rstd::thread::ThreadId owner { rstd::thread::current_id() };
        Mutex<Option<ImageLoadResult>> result;
        mutable Condvar ready;
    };

    struct Cache {
        ImageLoaderLimits limits;
        LruMap<ImageKey, ImageData> completed;
        HashMap<ImageKey, Arc<Pending>> pending;
        Serial bytes {}, evictions {};

        explicit Cache(ImageLoaderLimits options) : limits(options) {}

        void retain(const ImageKey &key, const ImageData &image, Vec<ImageData> &evicted) {
            const auto size = image.byte_size();
            if (limits.max_entries == usize(0) || size > limits.max_bytes)
                return;
            while (completed.len() >= limits.max_entries || bytes > limits.max_bytes - size) {
                auto oldest = completed.pop_lru().unwrap();
                bytes -= oldest.get<1>().byte_size();
                ++evictions;
                evicted.push(rstd::move(oldest).get<1>());
            }
            completed.insert(key.clone(), ImageData(image));
            bytes += size;
        }
    };

    Mutex<Cache> cache;

    explicit State(ImageLoaderLimits options) : cache(options) {}

    void publish(const ImageKey &key, const Pending &load, const ImageLoadResult &result) const {
        Vec<ImageData> evicted;
        {
            auto stored = cache.lock().unwrap();
            if (result.is_ok())
                stored->retain(key, *result, evicted);
            auto outcome = load.result.lock().unwrap();
            outcome->insert(share(result));
            stored->pending.remove(key);
        }
        load.ready.notify_all();
    }
};

ImageLoader::ImageLoader(ImageLoaderLimits limits) : state_(Box<State>::make(limits)) {}
ImageLoader::~ImageLoader() = default;

auto default_image_loader() -> const ImageLoader & {
    static const ImageLoader loader;
    return loader;
}

auto ImageLoader::stats() const -> ImageLoaderStats {
    auto cache = state_->cache.lock().unwrap();
    return { cache->limits, cache->completed.len(), cache->bytes, cache->evictions };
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
            load = Some(Arc<State::Pending>::make());
            state->pending.insert(key.clone(), load->clone());
            leader = true;
        }
    }
    auto pending = rstd::move(load).unwrap();
    if (!leader) {
        if (pending->owner == rstd::thread::current_id())
            return load_failed({ ImageReadStage::InvalidInput });
        auto outcome = pending->result.lock().unwrap();
        pending->ready.wait_while(outcome, [](const auto &value) {
            return value.is_none();
        });
        return share(**outcome);
    }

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
