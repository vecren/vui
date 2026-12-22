export module vui:document.phase;
import :document.memory;
import :state.graph;
import :state.tracking;
import :node.types;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui {
enum class UiPhase { Measure,
                     Placement,
                     Paint };
struct UiPhaseDiagnostic {
    UiId target;
    UiPhase phase;
    state::StateError error;
};
}

namespace vui {
struct DocumentQueryDependency {
    state::GraphView graph;
    state::NodeId value;
    state::Version version;
};
struct DocumentQueryReads {
    detail::DocumentVector<DocumentQueryDependency> values { detail::document_allocator() };
    auto current() const -> bool;
    auto replay() const -> Option<UiError>;
};
class DocumentQueryScope final : public state::ReadObserver {
    state::ReadObserver *consumer_ { state::ReadTracking::current() };
    state::ReadTracking tracking_ { *this };

  public:
    DocumentQueryReads reads;
    auto observed(const state::GraphView &, const state::NodeId &, state::Version) -> Option<state::StateError> override;
};
struct DocumentPhaseDependency {
    state::GraphView graph;
    state::NodeId value;
};
struct DocumentPhaseObservation {
    UiId target;
    UiPhase phase;
    Serial mount {};
    bool active {}, pending {};
    detail::DocumentVector<DocumentPhaseDependency> dependencies { detail::document_allocator() };
    detail::DocumentVector<state::Subscription> subscriptions { detail::document_allocator() };
    DocumentPhaseObservation(UiId node, UiPhase stage, Serial generation)
        : target(node), phase(stage), mount(generation) {}
    void close() {
        active = false;
        pending = false;
        subscriptions.clear();
    }
};
struct DocumentPhaseCandidate {
    Rc<DocumentPhaseObservation> observation;
    bool completed {};
    bool reused {};
};
class DocumentPhaseTransaction {
    struct Protection {
        state::GraphView graph;
        state::StateWriteGuard guard;
        state::Version epoch;
    };
    detail::DocumentVector<Protection> protections_ { detail::document_allocator() };
    detail::DocumentVector<UiPhaseDiagnostic> &diagnostics_;

  public:
    detail::DocumentVector<DocumentPhaseCandidate> candidates { detail::document_allocator() };
    bool published {}, repeated_layout {};
    explicit DocumentPhaseTransaction(detail::DocumentVector<UiPhaseDiagnostic> &diagnostics) : diagnostics_(diagnostics) {}
    auto protect(state::GraphView graph) -> Option<state::StateError>;
    auto observe_composition(state::GraphView) -> Result<state::ObservationBatch, state::StateError>;
    void report(UiId node, UiPhase phase, state::StateError error);
    void stage(Rc<DocumentPhaseObservation> observation, bool completed);
    auto ready() const -> Option<state::StateError>;
};
class DocumentPhaseReadScope final : public state::ReadObserver {
    DocumentPhaseTransaction &transaction_;
    Rc<DocumentPhaseObservation> observation_;
    bool previous_ {}, finished_ {};
    Option<state::StateError> error_;
    state::ReadTracking tracking_ { *this };

  public:
    DocumentPhaseReadScope(DocumentPhaseTransaction &transaction, UiId node, UiPhase phase, Serial mount, bool previous)
        : transaction_(transaction), observation_(rstd::rc::make_rc_in<DocumentPhaseObservation>(detail::document_allocator(), node, phase, mount)),
          previous_(previous) {}
    DocumentPhaseReadScope(const DocumentPhaseReadScope &) = delete;
    DocumentPhaseReadScope(DocumentPhaseReadScope &&) = delete;
    ~DocumentPhaseReadScope();
    auto observed(const state::GraphView &graph, const state::NodeId &value, state::Version) -> Option<state::StateError> override;
    auto finish(bool executed = true) -> Option<UiError>;
};
}
