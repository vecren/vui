export module vui.image:loader;
import :reader;

using namespace rstd::prelude;
using rstd::sync::Arc;

export namespace vui {
struct ImageConfiguration {
    Index pixel_width {}, pixel_height {};
    Scalar density { 1 };
};

class ImageKey {
    rstd::any::TypeId provider_;
    String source_;
    Vec<Serial> variants_;

    ImageKey(rstd::any::TypeId provider, String source, Vec<Serial> variants);

  public:
    template <class Provider>
    static auto make(String source, initializer_list<Serial> variants = {}) -> ImageKey {
        Vec<Serial> values;
        for (auto value : variants)
            values.push(Serial(value));
        return { rstd::any::TypeId::of<Provider>(), rstd::move(source), rstd::move(values) };
    }

    auto source() const [[clang::lifetimebound]] -> ref<str> { return source_.as_str(); }
    auto variants() const [[clang::lifetimebound]] -> slice<Serial> { return variants_.as_slice(); }
    auto clone() const -> ImageKey;
    auto operator==(const ImageKey &other) const -> bool;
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
    usize max_entries { 256 };
    Serial max_bytes { 64 * bytes_per(ByteUnit::MiB) };
};

struct ImageLoaderStats {
    ImageLoaderLimits limits;
    usize entries {};
    Serial bytes {}, evictions {};
};

using ImageLoadResult = Result<ImageData, Arc<ImageReadError>>;

class ImageLoader {
    struct State;
    Box<State> state_;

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
struct Impl<hash::Hash, vui::ImageKey> : ImplBase<vui::ImageKey> {
    template <class H>
    void hash(H &state) const noexcept {
        hash::hash_into(this->self().source(), state);
        for (auto value : this->self().variants())
            hash::write_value(state, value);
    }
};
} // namespace rstd
