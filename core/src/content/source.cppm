export module vui:content.source;
export import :image.types;
import :metadata;
import :runtime.wakeup;
using namespace rstd::prelude;

export namespace vui {
enum class ContentColorSpace { LinearSrgb,
                               Srgb };
enum class ContentAlpha { Opaque,
                          Premultiplied,
                          Straight };
enum class ContentOrigin { TopLeft,
                           BottomLeft };
enum class ContentFormat { Rgba8Unorm,
                           Rgba8Srgb,
                           Bgra8Unorm,
                           Bgra8Srgb,
                           Rgba16Float,
                           R11G11B10Float };
enum class ContentError { InvalidValue,
                          WrongProducer,
                          StaleFrame,
                          Closed,
                          Limit,
                          Busy };
struct TextureFrameInfo {
    Serial producer_session {}, frame_version {}, device_epoch {};
    Index width {}, height {};
    ContentFormat format { ContentFormat::Rgba8Unorm };
    ContentColorSpace color_space { ContentColorSpace::LinearSrgb };
    ContentAlpha alpha { ContentAlpha::Premultiplied };
    ContentOrigin origin { ContentOrigin::TopLeft };
    auto valid() const -> bool {
        return producer_session && frame_version && device_epoch && width && height &&
               (color_space == ContentColorSpace::LinearSrgb || color_space == ContentColorSpace::Srgb) &&
               (alpha == ContentAlpha::Opaque || alpha == ContentAlpha::Premultiplied ||
                alpha == ContentAlpha::Straight) &&
               (format == ContentFormat::Rgba8Unorm || format == ContentFormat::Rgba8Srgb ||
                format == ContentFormat::Bgra8Unorm || format == ContentFormat::Bgra8Srgb ||
                format == ContentFormat::Rgba16Float || format == ContentFormat::R11G11B10Float) &&
               (format != ContentFormat::R11G11B10Float || alpha == ContentAlpha::Opaque) &&
               ((format != ContentFormat::Rgba8Srgb && format != ContentFormat::Bgra8Srgb) ||
                color_space == ContentColorSpace::Srgb) &&
               (origin == ContentOrigin::TopLeft || origin == ContentOrigin::BottomLeft);
    }
    friend auto operator==(const TextureFrameInfo &, const TextureFrameInfo &) -> bool = default;
};
struct ScenePlacement {
    TextureFrameInfo frame;
    ImagePlacement image;
    auto content_position(Point local, ContentBounds bounds = ContentBounds::RequireInside) const -> Option<Point> {
        return image.content_position(local, bounds);
    }
};
struct TextureResource {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = TextureResource;
        auto info() const -> TextureFrameInfo { return rstd::trait_call<0>(this); }
        auto concurrent_read() const -> bool { return rstd::trait_call<1>(this); }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::info, &T::concurrent_read>;
};
class TextureFrame {
    using Resource = Box<rstd::dyn<TextureResource>>;
    struct Data {
        TextureFrameInfo info;
        Resource resource;
        bool concurrent_read {};
        Data(TextureFrameInfo i, Resource value, bool shared)
            : info(i), resource(rstd::move(value)), concurrent_read(shared) {}
    };
    rstd::sync::Arc<Data> data_;
    Option<detail::FrameMetadata> metadata_;
    TextureFrame(TextureFrameInfo info, Resource resource, bool shared)
        : data_(rstd::sync::Arc<Data>::make(info, rstd::move(resource), shared)) {}

  public:
    TextureFrame(const TextureFrame &other) : data_(other.data_.clone()) {
        if (other.metadata_)
            metadata_ = Some(other.metadata_->clone());
    }
    auto operator=(const TextureFrame &other) -> TextureFrame & {
        if (this != &other) {
            data_ = other.data_.clone();
            metadata_ = other.metadata_ ? Some(other.metadata_->clone()) : Option<detail::FrameMetadata> {};
        }
        return *this;
    }
    TextureFrame(TextureFrame &&) = default;
    auto operator=(TextureFrame &&) -> TextureFrame & = default;
    // A resource shared with the worker supports concurrent const access. The UI retains the final reference.
    template <class T>
        requires rstd::Impled<T, TextureResource>
    static auto from_resource(T resource) -> Result<TextureFrame, ContentError> {
        const auto &typed = resource;
        const auto info = rstd::as<TextureResource>(typed).info();
        if (!info.valid())
            return Err(ContentError::InvalidValue);
        const bool shared = rstd::as<TextureResource>(typed).concurrent_read();
        return Ok(TextureFrame(info, Resource::make(rstd::move(resource)), shared));
    }
    auto concurrent_read() const -> bool {
        return data_->concurrent_read && (!metadata_ || metadata_->concurrent_read());
    }
    auto valid() const -> bool { return bool(data_); }
    auto info() const -> TextureFrameInfo { return data_->info; }
    template <class T>
        requires rstd::Impled<T, TextureResource>
    auto resource_as() const [[clang::lifetimebound]] -> const T * {
        if (!valid())
            return nullptr;
        const auto resource = data_->resource.deref();
        if (resource.concrete_type_id() != rstd::any::TypeId::of<T>())
            return nullptr;
        return static_cast<const T *>(resource.as_raw_ptr());
    }
    template <class T>
    auto with_metadata(T value, bool concurrent_read = false) const -> TextureFrame {
        auto result = TextureFrame(*this);
        result.metadata_ = Some(detail::FrameMetadata::make(rstd::move(value), concurrent_read));
        return result;
    }
    template <class T>
    auto metadata() const -> const T * { return metadata_ ? metadata_->get<T>() : nullptr; }
};
class ContentSubscription {
    friend class ContentSource;
    rstd::sync::Arc<FrameWaker> listener_;
    explicit ContentSubscription(rstd::sync::Arc<FrameWaker> value) : listener_(rstd::move(value)) {}

  public:
    ContentSubscription(const ContentSubscription &) = delete;
    auto operator=(const ContentSubscription &) -> ContentSubscription & = delete;
    ContentSubscription(ContentSubscription &&) = default;
    auto operator=(ContentSubscription &&) -> ContentSubscription & = default;
};
class ContentSource {
    using Listener = rstd::sync::Weak<FrameWaker>;
    using PendingListeners = ::alloc::vec::SmallVec<Listener, 4>;
    struct Published {
        Serial revision { 1 }, last_version {}, wake_failures {};
        bool closed {};
        Option<TextureFrame> latest;
        Vec<Listener> listeners;

        void prune_listeners() {
            listeners.retain([](const auto &weak) {
                return !weak.expired();
            });
        }
        auto pending_listeners() -> PendingListeners {
            prune_listeners();
            return PendingListeners::from_slice(listeners.as_slice());
        }
    };
    struct State {
        Serial id { new_session() }, producer;
        rstd::sync::Mutex<Published> published;
        explicit State(Serial p) : producer(p) {}

        void notify(slice<Listener> listeners) const {
            Serial failed {};
            for (const auto &weak : listeners) {
                auto listener = weak.upgrade();
                if (listener && listener->request() == FrameWakeResult::Failed)
                    ++failed;
            }
            if (failed) {
                auto current = published.lock().unwrap();
                current->wake_failures += rstd::cmp::min(failed, ~Serial {} - current->wake_failures);
            }
        }
    };
    rstd::sync::Arc<State> state_;
    explicit ContentSource(Serial producer) : state_(rstd::sync::Arc<State>::make(producer)) {}

  public:
    ContentSource(const ContentSource &other) : state_(other.state_.clone()) {}
    auto operator=(const ContentSource &other) -> ContentSource & {
        if (this != &other)
            state_ = other.state_.clone();
        return *this;
    }
    ContentSource(ContentSource &&) = default;
    auto operator=(ContentSource &&) -> ContentSource & = default;
    static auto create(Serial producer_session) -> Result<ContentSource, ContentError> {
        if (!producer_session)
            return Err(ContentError::InvalidValue);
        return Ok(ContentSource(producer_session));
    }
    auto valid() const -> bool { return bool(state_); }
    auto id() const -> Serial { return state_->id; }
    auto producer_session() const -> Serial { return state_->producer; }
    auto revision() const -> Serial { return state_->published.lock().unwrap()->revision; }
    auto closed() const -> bool { return state_->published.lock().unwrap()->closed; }
    auto wake_failures() const -> Serial { return state_->published.lock().unwrap()->wake_failures; }
    // Source access and subscription lifetime are serialized by the source owner.
    auto subscribe(FrameWaker waker) const -> Result<ContentSubscription, ContentError> {
        if (!valid() || !waker.valid())
            return Err(ContentError::InvalidValue);
        auto current = state_->published.lock().unwrap();
        if (current->closed)
            return Err(ContentError::Closed);
        current->prune_listeners();
        auto listener = rstd::sync::Arc<FrameWaker>::make(rstd::move(waker));
        current->listeners.push(listener.downgrade());
        return Ok(ContentSubscription(rstd::move(listener)));
    }
    auto latest() const -> Option<TextureFrame> {
        auto current = state_->published.lock().unwrap();
        return current->latest.is_some() ? Some(TextureFrame(*current->latest)) : None();
    }
    auto publish(TextureFrame frame) -> Result<empty, ContentError> {
        if (!valid() || !frame.valid())
            return Err(ContentError::InvalidValue);
        auto state = state_.clone();
        PendingListeners listeners;
        Option<TextureFrame> retired;
        {
            auto current = state->published.lock().unwrap();
            if (current->closed)
                return Err(ContentError::Closed);
            const auto info = frame.info();
            if (info.producer_session != state->producer)
                return Err(ContentError::WrongProducer);
            if (info.frame_version <= current->last_version)
                return Err(ContentError::StaleFrame);
            if (current->revision == ~Serial {})
                return Err(ContentError::Limit);
            current->last_version = info.frame_version;
            retired = rstd::exchange(current->latest, Some(rstd::move(frame)));
            ++current->revision;
            listeners = current->pending_listeners();
        }
        retired = None();
        state->notify(listeners.as_slice());
        return Ok(empty {});
    }
    auto clear() -> Result<empty, ContentError> {
        if (!valid())
            return Err(ContentError::InvalidValue);
        auto state = state_.clone();
        PendingListeners listeners;
        Option<TextureFrame> retired;
        {
            auto current = state->published.lock().unwrap();
            if (current->closed)
                return Err(ContentError::Closed);
            if (current->latest.is_none())
                return Ok(empty {});
            if (current->revision == ~Serial {})
                return Err(ContentError::Limit);
            retired = current->latest.take();
            ++current->revision;
            listeners = current->pending_listeners();
        }
        retired = None();
        state->notify(listeners.as_slice());
        return Ok(empty {});
    }
    auto close() -> Result<empty, ContentError> {
        if (!valid())
            return Err(ContentError::InvalidValue);
        auto state = state_.clone();
        Vec<Listener> listeners;
        Option<TextureFrame> retired;
        {
            auto current = state->published.lock().unwrap();
            if (current->closed)
                return Ok(empty {});
            if (current->revision == ~Serial {})
                return Err(ContentError::Limit);
            retired = current->latest.take();
            current->closed = true;
            ++current->revision;
            listeners = rstd::move(current->listeners);
        }
        retired = None();
        state->notify(listeners.as_slice());
        return Ok(empty {});
    }
};
} // namespace vui
