module vui.host:platform.window_owner;
import vui.render;
import rstd;

namespace vui::host::detail {
using namespace rstd::prelude;

// A single host owns window mutation. Surface leases only retain the storage.
template <class T>
class WindowOwner {
    struct Storage {
        mutable T window;
    };
    rstd::sync::Arc<Storage> storage_ = rstd::sync::Arc<Storage>::make();

  public:
    WindowOwner() = default;
    WindowOwner(const WindowOwner &) = delete;
    auto operator=(const WindowOwner &) -> WindowOwner & = delete;
    WindowOwner(WindowOwner &&) = default;
    auto operator=(WindowOwner &&) -> WindowOwner & = default;

    auto operator*() -> T & { return storage_->window; }
    auto operator->() -> T * { return &storage_->window; }
    auto operator->() const -> const T * { return &storage_->window; }

    auto lease() const -> Box<dyn<gpu::SurfaceLifetime>> {
        return Box<dyn<gpu::SurfaceLifetime>>::make(storage_.clone());
    }

    // A presentation callback retains the storage for its specific operation.
    template <class R, class... Args>
    auto bind_presentation(R (T::*operation)(Args...)) const -> Box<dyn<rstd::FnMut<R(Args...)>>> {
        return Box<dyn<rstd::FnMut<R(Args...)>>>::make([storage = storage_.clone(), operation](Args... args) {
            return (storage->window.*operation)(rstd::move(args)...);
        });
    }
};
}
