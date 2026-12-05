export module vui:motion.drivers;
import :document.interface;
using namespace rstd::prelude;

export namespace vui {
enum class MotionError { InvalidValue,
                         Unavailable,
                         Reentrant,
                         Limit };
enum class MotionStatus { Running,
                          Idle,
                          Finished };
enum class MotionEndReason { Finished,
                             Cancelled };
struct MotionId {
    Serial owner {}, value {};
    friend auto operator==(const MotionId &, const MotionId &) -> bool = default;
};
struct MotionEvent {
    MotionId id;
    MotionEndReason reason;
    Serial time_ns {};
};
class MotionContext {
    UiDocument &document_;
    Serial now_;
    Serial earliest_tick_;
    Option<Serial> next_;
    BindingGuard driver_;
    Option<UiId> first_paint_;
    Vec<UiId> extra_paint_;
    bool frame_ {};
    friend class MotionRuntime;

  public:
    MotionContext(UiDocument &document, Serial now, BindingGuard driver, Option<Serial> processing_time = {})
        : document_(document), now_(now), earliest_tick_(rstd::min(now, processing_time.unwrap_or(now))),
          driver_(driver) {}
    auto now_ns() const -> Serial { return now_; }
    // Renew from each Running sample; this does not install a timer.
    auto request_frame() -> Result<empty, MotionError> {
        if (!driver_.alive())
            return Err(MotionError::Unavailable);
        frame_ = true;
        return Ok(empty {});
    }
    auto invalidate_paint(UiId id) -> Result<empty, MotionError> {
        if (!driver_.alive() || !document_.valid(id))
            return Err(MotionError::Unavailable);
        if (first_paint_.is_none()) {
            first_paint_ = Some(UiId(id));
            return Ok(empty {});
        }
        if (*first_paint_ == id)
            return Ok(empty {});
        for (auto target : extra_paint_)
            if (target == id)
                return Ok(empty {});
        if (extra_paint_.len() >= usize(255))
            return Err(MotionError::Limit);
        extra_paint_.push(UiId(id));
        return Ok(empty {});
    }
    auto write(PresentationLease &lease, const PresentationBatch &batch) -> Result<empty, MotionError> {
        if (!driver_.alive())
            return Err(MotionError::Unavailable);
        auto result = document_.write_presentation(lease, batch, Some(BindingGuard(driver_)));
        return result.is_ok() ? Result<empty, MotionError>(Ok(empty {}))
                              : Result<empty, MotionError>(Err(result.unwrap_err() == UiError::InvalidValue
                                                                   ? MotionError::InvalidValue
                                                                   : MotionError::Unavailable));
    }
    // Deadlines use processing time even when the animation sample is ahead of it.
    auto request_tick(Serial deadline) -> Result<empty, MotionError> {
        if (deadline < earliest_tick_)
            return Err(MotionError::InvalidValue);
        if (next_.is_none() || deadline < *next_)
            next_ = Some(deadline);
        return Ok(empty {});
    }
    auto next_tick() const -> Option<Serial> { return next_; }
};
struct MotionDriver {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = MotionDriver;
        auto sample(MotionContext &context, FrameTiming timing) -> Result<MotionStatus, MotionError> {
            return rstd::trait_call<0>(this, context, timing);
        }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::sample>;
};
struct MotionRegistration {
    MotionId id;
    Binding binding;
};
struct MotionBindOptions {
    bool notify_end { true };
};
struct MotionSchedule {
    Option<Serial> next_tick;
    bool continuous {};
};
class MotionRuntime {
    struct Entry {
        MotionId id;
        BindingGuard guard;
        Box<rstd::dyn<MotionDriver>> driver;
        MotionStatus status { MotionStatus::Running };
        Option<Serial> sampled, deadline;
        Serial sampled_now {};
        bool frame {}, frame_driven {};
        bool notify_end { true };

        auto continuous() const -> bool { return status == MotionStatus::Running && !frame_driven && !deadline; }
        auto earlier_tick(const Option<Serial> &next) const -> bool {
            return status == MotionStatus::Running && deadline && (!next || *deadline < *next);
        }
    };
    enum class Eligibility { None,
                             Sample,
                             Deadline };
    UiDocument &document_;
    Serial owner_ { new_session() }, next_ { 1 };
    Vec<Entry> entries_;
    Vec<MotionEvent> events_;
    bool busy_ {}, closed_ {};
    void notify_end(const Entry &entry, MotionEndReason reason, Serial time) {
        if (entry.notify_end)
            events_.push({ entry.id, reason, time });
    }
    static auto eligibility(const Entry &entry, Serial now, Serial time, bool frame) -> Eligibility {
        if (entry.deadline && now >= *entry.deadline)
            return (!entry.sampled || entry.sampled_now < now || *entry.sampled < time) ? Eligibility::Deadline
                                                                                        : Eligibility::None;
        if (!entry.sampled || (*entry.sampled < time && (entry.frame_driven ? entry.frame && frame : !entry.deadline)))
            return Eligibility::Sample;
        return Eligibility::None;
    }

  public:
    explicit MotionRuntime(UiDocument &document) : document_(document) {}
    template <class T>
        requires rstd::Impled<T, MotionDriver>
    auto bind(rstd::rc::Weak<T> receiver, MotionBindOptions options = {}) -> Result<MotionRegistration, MotionError> {
        if (closed_)
            return Err(MotionError::Unavailable);
        if (busy_)
            return Err(MotionError::Reentrant);
        if (entries_.len() + events_.len() >= usize(4096) || next_ == ~Serial {})
            return Err(MotionError::Limit);
        auto binding = document_.bindings().make(receiver);
        struct Adapter {
            rstd::rc::Weak<T> receiver;
            BindingGuard guard;
            auto sample(MotionContext &context, FrameTiming timing) -> Result<MotionStatus, MotionError> {
                auto value = receiver.upgrade();
                if (!guard.alive() || value.is_none())
                    return Err(MotionError::Unavailable);
                return rstd::as<MotionDriver>(*value->get()).sample(context, timing);
            }
        };
        MotionId id { owner_, next_++ };
        entries_.push({ .id = id,
                        .guard = binding.guard(),
                        .driver = Box<rstd::dyn<MotionDriver>>::make(Adapter { rstd::move(receiver), binding.guard() }),
                        .notify_end = options.notify_end });
        document_.bindings().wake();
        return Ok(MotionRegistration { id, rstd::move(binding) });
    }
    auto request(MotionId id) -> Result<empty, MotionError> {
        if (busy_)
            return Err(MotionError::Reentrant);
        for (auto &entry : entries_)
            if (entry.id == id && entry.guard.alive()) {
                entry.sampled = None();
                entry.deadline = None();
                entry.frame = false;
                entry.status = MotionStatus::Running;
                document_.bindings().wake();
                return Ok(empty {});
            }
        return Err(MotionError::Unavailable);
    }
    auto cancel(MotionId id) -> Result<empty, MotionError> {
        for (auto &entry : entries_)
            if (entry.id == id) {
                entry.guard.disconnect();
                return Ok(empty {});
            }
        return Err(MotionError::Unavailable);
    }
    auto sample(FrameTiming timing, bool frame = true, Vec<UiId> *paint = nullptr) -> Result<empty, MotionError> {
        if (busy_ || !document_.can_route())
            return Err(MotionError::Reentrant);
        if (closed_)
            return Ok(empty {});
        auto scope = document_.acquire_route();
        if (scope.is_err())
            return Err(MotionError::Reentrant);
        busy_ = true;
        struct Guard {
            bool &value;
            ~Guard() { value = false; }
        } guard { busy_ };
        auto time = timing.sample_time_ns();
        Option<MotionError> error;
        for (auto &entry : entries_) {
            if (paint && !entry.frame)
                continue;
            if (!entry.guard.alive()) {
                notify_end(entry, MotionEndReason::Cancelled, time);
                continue;
            }
            const auto eligible = eligibility(entry, timing.now_ns, time, frame);
            if (eligible == Eligibility::None)
                continue;
            auto sample = timing;
            const auto previous_deadline = entry.deadline;
            const bool deadline_due = eligible == Eligibility::Deadline;
            if (deadline_due && time < *previous_deadline)
                sample.sample_ns = Some(timing.now_ns);
            const auto sampled = sample.sample_time_ns();
            MotionContext context(document_, sampled, entry.guard, Some(Serial(timing.now_ns)));
            auto result = entry.driver->sample(context, sample);
            if (!entry.guard.alive()) {
                notify_end(entry, MotionEndReason::Cancelled, time);
                continue;
            }
            if (result.is_err()) {
                auto failure = result.unwrap_err();
                if (failure == MotionError::Unavailable) {
                    notify_end(entry, MotionEndReason::Cancelled, time);
                    entry.guard.disconnect();
                    continue;
                }
                error = Some(failure);
                break;
            }
            entry.sampled = Some(Serial(sampled));
            entry.sampled_now = timing.now_ns;
            entry.status = result.unwrap();
            entry.deadline = context.next_tick();
            if (entry.status == MotionStatus::Running && previous_deadline && !deadline_due &&
                (!entry.deadline || *previous_deadline < *entry.deadline))
                entry.deadline = previous_deadline;
            entry.frame_driven |= context.frame_;
            entry.frame = context.frame_ && entry.status == MotionStatus::Running;
            auto invalidate = [&](UiId id) {
                if (paint)
                    paint->push(UiId(id));
                else if (document_.invalidate_paint(id).is_err())
                    error = Some(MotionError::Unavailable);
            };
            if (context.first_paint_)
                invalidate(*context.first_paint_);
            for (auto id : context.extra_paint_)
                invalidate(id);
            if (entry.status == MotionStatus::Finished) {
                notify_end(entry, MotionEndReason::Finished, sampled);
                entry.guard.disconnect();
            }
        }
        entries_.retain([](const Entry &entry) {
            return entry.guard.alive();
        });
        if (error.is_some())
            return Err(*error);
        return Ok(empty {});
    }
    auto pending(FrameTiming timing, bool frame) const -> bool {
        const auto time = timing.sample_time_ns();
        for (const auto &entry : entries_)
            if (!entry.guard.alive() || eligibility(entry, timing.now_ns, time, frame) != Eligibility::None)
                return true;
        return false;
    }
    auto active() const -> bool {
        for (const auto &entry : entries_)
            if (entry.status == MotionStatus::Running &&
                (!entry.frame_driven || entry.frame || entry.deadline || !entry.sampled) && entry.guard.alive())
                return true;
        return false;
    }
    auto frame_requested() const -> bool {
        for (const auto &entry : entries_)
            if (entry.frame && entry.guard.alive())
                return true;
        return false;
    }
    auto continuous() const -> bool {
        for (const auto &entry : entries_)
            if (entry.continuous() && entry.guard.alive())
                return true;
        return false;
    }
    auto tick_due(FrameTiming timing, bool frame) const -> bool {
        const auto time = timing.sample_time_ns();
        // Even idle drivers can expire without notifying the registry.
        for (const auto &entry : entries_)
            if (!entry.guard.alive() || (entry.status == MotionStatus::Running &&
                                         eligibility(entry, timing.now_ns, time, frame) != Eligibility::None))
                return true;
        return false;
    }
    auto next_tick() const -> Option<Serial> {
        Option<Serial> next;
        for (const auto &entry : entries_)
            if (entry.earlier_tick(next) && entry.guard.alive())
                next = entry.deadline;
        return next;
    }
    auto schedule() const -> MotionSchedule {
        MotionSchedule result;
        for (const auto &entry : entries_) {
            if (entry.earlier_tick(result.next_tick)) {
                if (entry.guard.alive())
                    result.next_tick = entry.deadline;
            } else if (!result.continuous && entry.continuous() && entry.guard.alive()) {
                result.continuous = true;
            }
        }
        return result;
    }
    auto poll_events() -> Vec<MotionEvent> { return rstd::exchange(events_, Vec<MotionEvent> {}); }
    auto close() -> Result<empty, MotionError> {
        if (busy_)
            return Err(MotionError::Reentrant);
        closed_ = true;
        for (auto &entry : entries_) {
            entry.guard.disconnect();
            notify_end(entry, MotionEndReason::Cancelled, entry.sampled.is_some() ? *entry.sampled : 0);
        }
        entries_.clear();
        return Ok(empty {});
    }
};
} // namespace vui
