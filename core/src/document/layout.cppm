export module vui:document.layout;
import :document.memory;
import :node.types;
import :layout.types;
import :document.snapshot;
import :binding.signal;
import :document.reveal;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

namespace vui {
struct DocumentCrossAlignment {
    Alignment value;
    bool horizontal;
    auto operator==(const DocumentCrossAlignment &) const -> bool = default;
};

class DocumentLayoutDiagnostics {
    rstd::collections::BTreeMap<Index, UiId> conflicts_;
    detail::DocumentVector<LayoutDiagnostic> failures_ { detail::document_allocator() };
    mutable Option<detail::DocumentVector<LayoutDiagnostic>> combined_;

  public:
    void conflict(UiId id, bool present) {
        auto previous = conflicts_.get(id.slot);
        if (present ? previous && **previous == id : !previous)
            return;
        if (present)
            conflicts_.insert(id.slot, id);
        else
            conflicts_.remove(id.slot);
        combined_ = None();
    }
    void clear() {
        conflicts_.clear();
        clear_failures();
        combined_ = None();
    }
    void clear_failures() { restore_failures(usize()); }
    void push(LayoutDiagnostic value) {
        failures_.push(rstd::move(value));
        combined_ = None();
    }
    auto failure_count() const -> usize { return failures_.len(); }
    auto last_failure_on(UiId id) const -> bool {
        return !failures_.is_empty() && failures_[failures_.len() - usize(1)].node == id;
    }
    void restore_failures(usize size) {
        if (failures_.len() <= size)
            return;
        failures_.truncate(size);
        combined_ = None();
    }
    auto failures() const -> slice<LayoutDiagnostic> { return failures_.as_slice(); }
    auto view() const -> slice<LayoutDiagnostic> {
        if (conflicts_.is_empty())
            return failures_.as_slice();
        if (!combined_) {
            auto result = detail::DocumentVector<LayoutDiagnostic>::with_capacity_in(
                conflicts_.len() + failures_.len(),
                detail::document_allocator());
            auto conflicts = conflicts_.values();
            while (auto id = conflicts.next())
                result.push({ **id, LayoutIssue::ConstraintConflict });
            for (const auto &diagnostic : failures_)
                result.push(LayoutDiagnostic(diagnostic));
            combined_ = Some(rstd::move(result));
        }
        return combined_->as_slice();
    }
};

struct DocumentGeometryValue {
    Option<RelativeGeometry> relative;
    Option<ModifierCoordinates> coordinates;
    auto operator==(const DocumentGeometryValue &) const -> bool = default;
};

struct DocumentGeometryObserver {
    UiId source, reference;
    Option<NodeStateKey> role;
    bool coordinates {};
    Signal<void(const DocumentGeometryValue &)> changed;
    BindingGuard subscriber;
    DocumentGeometryValue published;
    detail::DocumentVector<UiId> dependencies { detail::document_allocator() };
    bool initialized {};
    DocumentGeometryObserver(UiId from, UiId to, Option<NodeStateKey> position, bool read_coordinates)
        : source(from), reference(to), role(position), coordinates(read_coordinates) {}
};

struct DocumentViewportObserver {
    Signal<void(ViewportMetrics)> changed;
    detail::DocumentVector<BindingGuard> subscribers { detail::document_allocator() };
    Option<ViewportMetrics> published;
    Serial mount {};
};

struct DocumentViewportLayout {
    ScrollAxes axes;
    ViewportLayoutOptions options;
    Point requested;
    ViewportMetrics metrics;
    Option<Rc<DocumentViewportObserver>> observer;
    Option<LayoutConstraints> measure_bounds;
    bool child_measures_bounds {};
    bool requires_bounds {};
};
} // namespace vui
