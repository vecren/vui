export module vui:image.loader;
import :image.reader;
import :image.memory;
import :image.types;
import :types;
import rstd;

using namespace rstd::prelude;
using rstd::sync::Arc;

export namespace vui {
struct ImageConfiguration {
    Index pixel_width {}, pixel_height {};
    Scalar density { 1 };
};

class ImageKey {
    friend struct rstd::Impl<rstd::hash::Hash, ImageKey>;
    using Variants = ::alloc::vec::Vec<Serial, rstd::alloc::SharedAllocator>;
    rstd::any::TypeId provider_;
    rstd::bytes::Bytes source_;
    Variants variants_;

    ImageKey(rstd::any::TypeId provider, rstd::bytes::Bytes source, Variants variants);

  public:
    template <class Provider>
    static auto make(String source, initializer_list<Serial> variants = {}) -> ImageKey {
        auto control = image_allocator(ImageMemoryKind::Control);
        Variants values(control.clone());
        for (auto value : variants)
            values.push(Serial(value));
        return { rstd::any::TypeId::of<Provider>(), rstd::bytes::Bytes::copy_from_slice_in(source.as_str().as_bytes(), rstd::move(control)), rstd::move(values) };
    }

    auto source() const [[clang::lifetimebound]] -> ref<str> {
        [[unsafe]] { return rstd::str_::from_utf8_unchecked(source_.as_slice()); }
    }
    auto variants() const [[clang::lifetimebound]] -> slice<Serial> { return variants_.as_slice(); }
    auto clone() const -> ImageKey;
    auto operator==(const ImageKey &other) const noexcept -> bool;
};

struct ImageProvider {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = ImageProvider;
        // Equal keys must load interchangeable images.
        auto obtain_key(const ImageConfiguration &configuration) const -> Result<ImageKey, ImageReadError> {
            return rstd::trait_call<0>(this, configuration);
        }
        // Loaded images must support concurrent reads.
        auto load(const ImageKey &key) const -> Result<ImageData, ImageReadError> {
            return rstd::trait_call<1>(this, key);
        }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::obtain_key, &T::load>;
};

struct ImageLoaderLimits {
    usize max_entries { usize::MAX };
    Serial max_bytes { ~Serial {} };
};

struct ImageLoaderStats {
    ImageLoaderLimits limits;
    usize entries {};
    Serial bytes {}, evictions {};
};

using ImageLoadResult = Result<ImageData, Arc<ImageReadError>>;

class ImageLoader {
    struct State;
    using Storage = ::alloc::boxed::Box<State, rstd::alloc::SharedAllocator>;
    Storage state_;

  public:
    explicit ImageLoader(ImageLoaderLimits limits = {});
    ~ImageLoader();
    ImageLoader(const ImageLoader &) = delete;
    auto operator=(const ImageLoader &) -> ImageLoader & = delete;

    // Counts decoded pixels held in the completed cache.
    auto stats() const -> ImageLoaderStats;

    // Runs the provider on the caller's thread and waits for any matching in-flight request.
    auto resolve(ref<rstd::dyn<ImageProvider>> provider, const ImageConfiguration &configuration = {}) const
        -> ImageLoadResult;

    template <class Provider>
        requires rstd::Impled<Provider, ImageProvider>
    auto resolve(const Provider &provider, const ImageConfiguration &configuration = {}) const -> ImageLoadResult {
        return resolve(rstd::dyn<ImageProvider>::from_ref(provider), configuration);
    }
};

// Reuses decoded images across components in the same process.
auto default_image_loader() -> const ImageLoader &;
} // namespace vui

export namespace rstd {
template <>
struct Impl<cmp::PartialEq<vui::ImageKey>, vui::ImageKey> : cmp::PartialEqFromOperator<vui::ImageKey> {};
template <>
struct Impl<cmp::Eq, vui::ImageKey> {};
template <>
struct Impl<hash::Hash, vui::ImageKey> : ImplBase<vui::ImageKey> {
    template <Impled<hash::Hasher> H>
    void hash(H &state) const noexcept {
        const auto &key = this->self();
        hash::hash_into(key.provider_, state);
        hash::hash_into(key.source(), state);
        const auto variants = key.variants();
        hash::hash_into(variants.len(), state);
        for (auto value : variants)
            hash::hash_into(value, state);
    }
};
} // namespace rstd

export namespace vui {
// Completed results only; callers own synchronization and in-flight work.
template <class Value>
class ImageCache {
    struct Entry {
        Value value;
        Serial cost;
    };

    ImageLoaderLimits limits_;
    rstd::collections::LruMap<ImageKey, Entry, rstd::hash::RandomState,
                              ::alloc::collections::DefaultHashEqual<ImageKey>, rstd::alloc::SharedAllocator>
        completed_;
    Serial bytes_ {}, evictions_ {};

    template <class A>
    void drop(Entry entry, Vec<Value, A> *retired) {
        bytes_ -= entry.cost;
        if (retired)
            retired->push(rstd::move(entry.value));
    }

    template <class A>
    void evict(Vec<Value, A> *retired) {
        auto oldest = completed_.pop_lru().unwrap();
        drop(rstd::move(oldest).template get<1>(), retired);
        ++evictions_;
    }

  public:
    explicit ImageCache(ImageLoaderLimits limits = {})
        : limits_(limits), completed_({}, {}, image_allocator(ImageMemoryKind::Control)) {}

    auto stats() const -> ImageLoaderStats { return { limits_, completed_.len(), bytes_, evictions_ }; }

    auto can_store(Serial cost) const -> bool {
        return limits_.max_entries != usize(0) && limits_.max_bytes != 0 && cost <= limits_.max_bytes;
    }

    auto get(const ImageKey &key) [[clang::lifetimebound]] -> Option<ref<Value>> {
        if (auto stored = completed_.get(key))
            return Some(ref<Value>::from_ref((**stored).value));
        return None();
    }

    auto peek(const ImageKey &key) const [[clang::lifetimebound]] -> Option<ref<Value>> {
        if (auto stored = completed_.peek(key))
            return Some(ref<Value>::from_ref((**stored).value));
        return None();
    }

    auto take(const ImageKey &key) -> Option<Value> {
        auto stored = completed_.remove(key);
        if (!stored)
            return None();
        bytes_ -= stored->cost;
        return Some(rstd::move(stored).unwrap().value);
    }

    // Replacement invalidates the old result even if the new one cannot be cached.
    // Pass retired to defer payload destruction until after releasing the caller's lock.
    template <class A = ::alloc::Global>
    auto insert(ImageKey key, Value value, Serial cost, Vec<Value, A> *retired = nullptr) -> bool {
        if (auto previous = completed_.remove(key))
            drop(rstd::move(previous).unwrap(), retired);
        if (!can_store(cost)) {
            if (retired)
                retired->push(rstd::move(value));
            return false;
        }
        while (completed_.len() >= limits_.max_entries || bytes_ > limits_.max_bytes - cost)
            evict(retired);
        completed_.insert(rstd::move(key), Entry { rstd::move(value), cost });
        bytes_ += cost;
        return true;
    }

    void clear() {
        completed_.clear();
        bytes_ = 0;
    }

    template <class A = ::alloc::Global>
    void set_limits(ImageLoaderLimits limits, Vec<Value, A> *retired = nullptr) {
        limits_ = limits;
        while (!completed_.is_empty() &&
               (!can_store(bytes_) || completed_.len() > limits_.max_entries))
            evict(retired);
    }
};
} // namespace vui
