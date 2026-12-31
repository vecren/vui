export module vui.host:desktop_request;
import :desktop;
import rstd;

using namespace rstd::prelude;
using rstd::rc::Rc;
using rstd::rc::Weak;
using rstd::rc::make_rc;

export namespace vui::host {
namespace detail {
template <class T>
struct DesktopReply;
}
template <class T>
class DesktopRequest;

// UI-thread handle. Moving transfers the sole responsibility for cleanup.
class DesktopLease {
    using Cleanup = Box<dyn<rstd::FnMut<void()>>>;
    Option<Cleanup> cleanup_;
    template <class>
    friend struct detail::DesktopReply;
    template <class>
    friend class DesktopRequest;
    void release() { cleanup_ = None(); }

  public:
    DesktopLease() = default;
    template <class F>
    explicit DesktopLease(F cleanup) : cleanup_(Some(Cleanup::make(rstd::move(cleanup)))) {}
    DesktopLease(const DesktopLease &) = delete;
    DesktopLease(DesktopLease &&other) : cleanup_(other.cleanup_.take()) {}
    auto operator=(DesktopLease &&other) -> DesktopLease & {
        if (this != &other) {
            close();
            cleanup_ = other.cleanup_.take();
        }
        return *this;
    }
    ~DesktopLease() { close(); }
    void close() {
        if (auto f = cleanup_.take())
            (**f)();
    }
    explicit operator bool() const { return cleanup_.is_some(); }
};

template <class T>
using DesktopOutcome = Result<T, DesktopError>;

namespace detail {
template <class T>
struct DesktopReply {
    using Callback = Box<dyn<rstd::FnMut<void(DesktopOutcome<T>)>>>;
    Option<DesktopOutcome<T>> result;
    Option<Callback> callback;
    Option<rstd::task::Waker> waker;
    bool settled {};
    DesktopLease cancel;

    void finish(DesktopOutcome<T> value) {
        if (settled)
            return;
        settled = true;
        cancel.release();
        if (auto action = callback.take()) {
            (**action)(rstd::move(value));
            return;
        }
        result = Some(rstd::move(value));
        if (auto wake = waker.take())
            rstd::move(*wake).wake();
    }
};
}

template <class T>
class DesktopPromise;

// A single consumer may await the request, take a ready result or attach a callback.
template <class T>
class [[nodiscard]] DesktopRequest {
    using Reply = detail::DesktopReply<T>;
    Rc<Reply> reply_;
    friend class DesktopPromise<T>;
    DesktopRequest(Rc<Reply> reply, DesktopLease cancel)
        : reply_(rstd::move(reply)) { reply_.get()->cancel = rstd::move(cancel); }

  public:
    using Output = DesktopOutcome<T>;
    DesktopRequest(const DesktopRequest &) = delete;
    DesktopRequest(DesktopRequest &&) = default;
    auto operator=(DesktopRequest &&) -> DesktopRequest & = default;
    auto detach() && -> DesktopResult
        requires rstd::mtp::same_as<T, empty>
    {
        if (auto value = take_result())
            return rstd::move(*value);
        if (!pending())
            return Err(DesktopError::Failed);
        reply_.get()->cancel.release();
        reply_ = {};
        return Ok(empty {});
    }
    static auto ready(Output result) -> DesktopRequest {
        auto reply = make_rc<Reply>();
        reply.get()->finish(rstd::move(result));
        return DesktopRequest(rstd::move(reply), {});
    }
    auto take_result() -> Option<Output> { return reply_ ? reply_.get()->result.take() : Option<Output> {}; }
    auto pending() const -> bool { return reply_ && !reply_->settled; }
    void cancel() {
        if (!pending())
            return;
        auto reply = reply_.clone();
        auto cancel = rstd::move(reply.get()->cancel);
        cancel.close();
        reply.get()->finish(Err(DesktopError::Cancelled));
    }
    auto poll(mut_ref<DesktopRequest> self, rstd::task::Context &cx) -> rstd::task::Poll<Output> {
        if (auto result = self->take_result())
            return rstd::task::Poll<Output>::Ready(rstd::move(*result));
        if (!self->pending())
            return rstd::task::Poll<Output>::Ready(Output(Err(DesktopError::Failed)));
        self->reply_.get()->waker = Some(cx.waker().clone());
        return rstd::task::Poll<Output>::Pending();
    }
    template <class F>
    auto then(F action) && -> DesktopLease {
        if (auto value = take_result()) {
            action(rstd::move(*value));
            return {};
        }
        if (!pending())
            return {};
        reply_.get()->callback = Some(Reply::Callback::make(rstd::move(action)));
        return DesktopLease([request = rstd::move(*this)] {});
    }
};

template <class T>
class DesktopPromise {
    using Reply = detail::DesktopReply<T>;
    Weak<Reply> reply_;

  public:
    auto request(DesktopLease cancel = {}) -> DesktopRequest<T> {
        if (pending())
            return DesktopRequest<T>::ready(Err(DesktopError::Busy));
        auto reply = make_rc<Reply>();
        reply_ = reply.downgrade();
        return DesktopRequest<T>(rstd::move(reply), rstd::move(cancel));
    }
    auto pending() const -> bool {
        auto reply = reply_.upgrade();
        return reply && !(*reply)->settled;
    }
    void disconnect() const {
        if (auto reply = reply_.upgrade())
            reply->get()->callback = None();
    }
    void finish(DesktopOutcome<T> value) const {
        if (auto reply = reply_.upgrade())
            reply->get()->finish(rstd::move(value));
    }
};

struct FileChooser {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = FileChooser;
        auto choose_files(FileChooserOptions options) const -> DesktopRequest<Vec<String>> {
            return rstd::trait_call<0>(this, rstd::move(options));
        }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::choose_files>;
};
}
