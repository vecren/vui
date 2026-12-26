export module vui:content.source;
export import :types;
import :runtime.wakeup;
using namespace rstd::prelude;

export namespace vui {
using vecdraw::ContentSelection;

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
    auto snapshot() const -> ContentSelection {
        const auto current = state_->published.lock().unwrap();
        return { id(), current->revision, current->latest ? Some(TextureFrame(*current->latest)) : None<TextureFrame>() };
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
