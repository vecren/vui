export module vui:state.observation;
import rstd;
import :state.graph;
import :state.tracking;
using namespace rstd::prelude;
using rstd::rc::Rc;

namespace vui::state {
struct ObservedRead {
    GraphView graph;
    NodeId value;
    Version version;
};

class ReadCapture : public ReadObserver {
    ReadObserver *parent_;

  public:
    Vec<ObservedRead> reads;
    Option<StateError> error;
    explicit ReadCapture(ReadObserver *parent = nullptr) : parent_(parent) {}
    auto observed(const GraphView &, const NodeId &, Version) -> Option<StateError> override;
    auto contains(NodeId value) const -> bool;
};

export class ReadObservation {
    struct Watch {
        NodeId id;
        Subscription subscription;
        bool committed;
    };
    struct Scope final : ReadCapture {
        using Callback = Box<rstd::dyn<rstd::FnMut<void(Invalidation)>>>;
        Callback notify;
        Vec<Watch> watches;
        bool reading {}, cleared {}, pending {}, notifying {};

        explicit Scope(Callback callback) : notify(rstd::move(callback)) {}
        void failed(const GraphView &, const NodeId &, Version, StateError) override;
        auto publish(const Rc<Scope> &, bool success) -> Option<StateError>;
    };
    Rc<Scope> scope_;

  public:
    ReadObservation() = default;
    template <class F>
    explicit ReadObservation(F invalidate)
        : scope_(rstd::rc::make_rc<Scope>(Scope::Callback::make(rstd::move(invalidate)))) {}
    ReadObservation(const ReadObservation &) = delete;
    ReadObservation(ReadObservation &&) = default;
    auto operator=(ReadObservation &&) -> ReadObservation &;
    ~ReadObservation() { clear(); }
    void clear();

    // Invalidation only schedules work. Re-read after graph notification has finished.
    template <class Read>
    auto observe_reads(Read &&read) -> decltype(read()) {
        auto scope = scope_.clone();
        if (!scope)
            return Err(StateError::Closed);
        auto &capture = *scope.get();
        if (capture.reading || capture.notifying)
            return Err(StateError::Reentrant);
        capture.reading = true;
        capture.pending = capture.cleared = false;
        struct Guard {
            Scope &scope;
            ~Guard() {
                scope.reads.clear();
                scope.error = None();
                scope.reading = false;
            }
        } guard { capture };
        auto result = [&] {
            ReadTracking tracking(capture);
            return read();
        }();
        if (capture.cleared)
            return Err(StateError::Closed);
        if (auto error = capture.publish(scope, result.is_ok()); error.is_some())
            return Err(*error);
        return result;
    }
};
} // namespace vui::state
