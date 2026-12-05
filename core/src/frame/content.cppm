export module vui:frame.content;
import :document.interface;
import :frame.types;
using namespace rstd::prelude;

export namespace vui {
enum class FrameContentStatus { Running,
                                Idle };
struct FrameContentDriver {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = FrameContentDriver;
        auto prepare(const UiUpdate &accepted, SurfaceInfo surface) -> Result<FrameContentStatus, FrameError> {
            return rstd::trait_call<0>(this, accepted, surface);
        }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::prepare>;
};
struct FrameOverlayDriver {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = FrameOverlayDriver;
        auto record(const UiUpdate &accepted, SurfaceInfo surface, Vec<FrameDraw> &draws)
            -> Result<FrameContentStatus, FrameError> {
            return rstd::trait_call<0>(this, accepted, surface, draws);
        }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::record>;
};
class FrameContentRuntime {
    struct Entry {
        BindingGuard guard;
        Box<rstd::dyn<FrameContentDriver>> driver;
        FrameContentStatus status { FrameContentStatus::Running };
    };
    struct Overlay {
        BindingGuard guard;
        Box<rstd::dyn<FrameOverlayDriver>> driver;
        FrameContentStatus status { FrameContentStatus::Running };
        bool drew {};
    };
    UiDocument &document_;
    Vec<Entry> entries_;
    Vec<Overlay> overlays_;
    bool busy_ {}, closed_ {};

  public:
    explicit FrameContentRuntime(UiDocument &document) : document_(document) {}
    template <class T>
        requires rstd::Impled<T, FrameContentDriver>
    auto bind(rstd::rc::Weak<T> receiver) -> Result<Binding, FrameError> {
        if (closed_ || busy_)
            return Err(FrameError::InvalidContent);
        if (entries_.len() >= usize(4096))
            return Err(FrameError::Limit);
        auto binding = document_.bindings().make(receiver);
        struct Adapter {
            rstd::rc::Weak<T> receiver;
            auto prepare(const UiUpdate &accepted, SurfaceInfo surface) -> Result<FrameContentStatus, FrameError> {
                auto value = receiver.upgrade();
                if (!value)
                    return Ok(FrameContentStatus::Idle);
                return rstd::as<FrameContentDriver>(*value->get()).prepare(accepted, surface);
            }
        };
        entries_.push({ binding.guard(), Box<rstd::dyn<FrameContentDriver>>::make(Adapter { rstd::move(receiver) }) });
        document_.bindings().wake();
        return Ok(rstd::move(binding));
    }
    // Visual-only draws in surface coordinates, following the scene and preceding caller overlays.
    template <class T>
        requires rstd::Impled<T, FrameOverlayDriver>
    auto bind_overlay(rstd::rc::Weak<T> receiver) -> Result<Binding, FrameError> {
        if (closed_ || busy_)
            return Err(FrameError::InvalidContent);
        if (overlays_.len() >= usize(4096))
            return Err(FrameError::Limit);
        auto binding = document_.bindings().make(receiver);
        struct Adapter {
            rstd::rc::Weak<T> receiver;
            auto record(const UiUpdate &accepted, SurfaceInfo surface, Vec<FrameDraw> &draws)
                -> Result<FrameContentStatus, FrameError> {
                auto value = receiver.upgrade();
                if (!value)
                    return Ok(FrameContentStatus::Idle);
                return rstd::as<FrameOverlayDriver>(*value->get()).record(accepted, surface, draws);
            }
        };
        overlays_.push({ binding.guard(), Box<rstd::dyn<FrameOverlayDriver>>::make(Adapter { rstd::move(receiver) }) });
        document_.bindings().wake();
        return Ok(rstd::move(binding));
    }
    auto request(const BindingGuard &guard) -> Result<empty, FrameError> {
        if (closed_ || busy_)
            return Err(FrameError::InvalidContent);
        for (auto &entry : entries_)
            if (entry.guard.alive() && entry.guard.same_binding(guard)) {
                entry.status = FrameContentStatus::Running;
                document_.bindings().wake();
                return Ok(empty {});
            }
        for (auto &overlay : overlays_)
            if (overlay.guard.alive() && overlay.guard.same_binding(guard)) {
                overlay.status = FrameContentStatus::Running;
                document_.bindings().wake();
                return Ok(empty {});
            }
        return Err(FrameError::InvalidContent);
    }
    auto prepare(auto refresh, SurfaceInfo surface) -> Result<empty, FrameError> {
        if (closed_ || busy_)
            return Err(FrameError::InvalidContent);
        busy_ = true;
        struct Guard {
            bool &value;
            ~Guard() { value = false; }
        } guard { busy_ };
        entries_.retain([](const Entry &entry) {
            return entry.guard.alive();
        });
        for (auto &entry : entries_) {
            if (!entry.guard.alive())
                continue;
            auto accepted = refresh();
            if (accepted.is_err())
                return Err(accepted.unwrap_err());
            auto result = entry.driver->prepare(**accepted, surface);
            if (!entry.guard.alive())
                continue;
            if (result.is_err()) {
                entry.status = FrameContentStatus::Running;
                return Err(result.unwrap_err());
            }
            entry.status = *result;
        }
        return Ok(empty {});
    }
    auto record_overlays(const UiUpdate &accepted, SurfaceInfo surface, Vec<FrameDraw> &draws)
        -> Result<empty, FrameError> {
        if (closed_ || busy_)
            return Err(FrameError::InvalidContent);
        if (overlays_.is_empty())
            return Ok(empty {});
        busy_ = true;
        struct Guard {
            bool &value;
            ~Guard() { value = false; }
        } guard { busy_ };
        overlays_.retain([](const Overlay &overlay) {
            return overlay.guard.alive();
        });
        for (auto &overlay : overlays_) {
            if (!overlay.guard.alive())
                continue;
            const auto begin = draws.len();
            auto result = overlay.driver->record(accepted, surface, draws);
            if (result.is_err()) {
                overlay.status = FrameContentStatus::Running;
                return Err(result.unwrap_err());
            }
            if (!overlay.guard.alive())
                draws.truncate(begin);
            overlay.status = *result;
            overlay.drew = draws.len() != begin;
        }
        return Ok(empty {});
    }
    auto active() const -> bool {
        for (const auto &entry : entries_)
            if (entry.guard.alive() && entry.status == FrameContentStatus::Running)
                return true;
        for (const auto &overlay : overlays_)
            if (overlay.guard.alive() ? overlay.status == FrameContentStatus::Running : overlay.drew)
                return true;
        return false;
    }
    void close() {
        closed_ = true;
        for (auto &entry : entries_)
            entry.guard.disconnect();
        for (auto &overlay : overlays_)
            overlay.guard.disconnect();
        entries_.clear();
        overlays_.clear();
    }
};
}
