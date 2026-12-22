export module vui:document.layout;
import :document.memory;
import :layout.protocol;
import :modifier.protocol;
import :node.types;
import :layout.types;
import :document.snapshot;
import :binding.signal;
import :document.reveal;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

namespace vui {
enum class MeasureMode : unsigned char { Normal,
                                         Intrinsic,
                                         MaxWidth,
                                         MaxHeight };

inline auto query_axis(MeasureMode mode) -> Option<IntrinsicAxis> {
    if (mode == MeasureMode::MaxWidth)
        return Some(IntrinsicAxis::Width);
    if (mode == MeasureMode::MaxHeight)
        return Some(IntrinsicAxis::Height);
    return None();
}
inline auto query_mode(IntrinsicAxis axis) -> MeasureMode {
    return axis == IntrinsicAxis::Width ? MeasureMode::MaxWidth : MeasureMode::MaxHeight;
}
inline auto query_limits(LayoutConstraints limits, IntrinsicAxis axis) -> LayoutConstraints {
    if (axis == IntrinsicAxis::Width) {
        limits.min_width = 0;
        limits.max_width = None();
    } else {
        limits.min_height = 0;
        limits.max_height = None();
    }
    return limits;
}

class DocumentPadding {
    struct Entry {
        Rc<Entry> parent;
        Option<PaddingValues> key;
        Insets value;
        Entry(const Rc<Entry> &ancestor, Option<PaddingValues> source, Insets padding)
            : parent(ancestor), key(rstd::move(source)), value(padding) {}
        Entry(const Entry &) = delete;
        auto operator=(const Entry &) -> Entry & = delete;
    };
    Rc<Entry> head_;

  public:
    auto consumed() const -> Insets {
        for (auto entry = head_.get(); entry; entry = entry->parent.get())
            if (!entry->key)
                return entry->value;
        return {};
    }
    auto measured(const PaddingValues &key) const -> Option<Insets> {
        for (auto entry = head_.get(); entry; entry = entry->parent.get())
            if (entry->key && *entry->key == key)
                return Some(Insets(entry->value));
        return None();
    }
    auto extend(Option<PaddingValues> key, Insets value) const -> DocumentPadding {
        DocumentPadding result;
        result.head_ = rstd::rc::make_rc_in<Entry>(detail::document_allocator(), head_, rstd::move(key), value);
        return result;
    }
    auto operator==(const DocumentPadding &other) const -> bool {
        auto a = head_.get(), b = other.head_.get();
        while (a != b) {
            if (!a || !b || a->key != b->key || a->value != b->value)
                return false;
            a = a->parent.get();
            b = b->parent.get();
        }
        return true;
    }
};

struct DocumentPaddingScope {
    DocumentPadding &current;
    DocumentPadding saved;
    DocumentPaddingScope(DocumentPadding &environment, DocumentPadding next)
        : current(environment), saved(rstd::exchange(environment, rstd::move(next))) {}
    ~DocumentPaddingScope() { current = rstd::move(saved); }
};

template <class Base>
struct DocumentMeasureContext : Base {
    DocumentPadding &padding;
    Option<UiError> error;
    mutable bool reads_padding {};
    explicit DocumentMeasureContext(DocumentPadding &environment) : padding(environment) {}
    auto consumed_window_insets() const -> Insets override {
        reads_padding = true;
        return padding.consumed();
    }
    auto measured_padding(const PaddingValues &key) const -> Option<Insets> override {
        reads_padding = true;
        return padding.measured(key);
    }
};

struct DocumentModifierMeasure : DocumentMeasureContext<ModifierMeasureContext> {
    MeasureMode mode;
    bool called {};
    DocumentModifierMeasure(DocumentPadding &environment, MeasureMode pass)
        : DocumentMeasureContext(environment), mode(pass) {}
    virtual auto next_modifier(LayoutConstraints constraints, MeasureMode pass) -> Result<Size, UiError> = 0;
    auto intrinsic_axis() const -> Option<IntrinsicAxis> override { return query_axis(mode); }
    auto query_content(IntrinsicAxis axis, LayoutConstraints limits) -> Result<Scalar, UiError> override {
        if (called || !limits.valid() || axis > IntrinsicAxis::Height) {
            error = Some(UiError::InvalidValue);
            return Err(*error);
        }
        // Queries may depend on consumed padding even when the final measure doesn't.
        reads_padding = true;
        auto result = next_modifier(query_limits(limits, axis), query_mode(axis));
        if (!result)
            return Err(result.unwrap_err());
        return Ok(Scalar(axis == IntrinsicAxis::Width ? result->width : result->height));
    }
    auto measure_content(LayoutConstraints limits) -> Result<Size, UiError> override {
        if (called || !limits.valid()) {
            error = Some(UiError::InvalidValue);
            return Err(*error);
        }
        called = true;
        auto result = next_modifier(limits, mode);
        if (result.is_err())
            error = Some(result.unwrap_err());
        return result;
    }
    auto measure_content_consuming(LayoutConstraints limits, Insets value) -> Result<Size, UiError> override {
        const auto prior = consumed_window_insets();
        const auto total = prior + value;
        if (!value.valid_padding() || !total.valid_padding()) {
            error = Some(UiError::InvalidValue);
            return Err(*error);
        }
        if (total == prior)
            return measure_content(limits);
        DocumentPaddingScope scope(padding, padding.extend(None(), total));
        return measure_content(limits);
    }
};

struct DocumentLayoutInspection {
    struct Sample : LayoutMeasurement {
        UiId node;
        template <class T>
        void append(Vec<T> &entries, T value) {
            if (entries.len() < usize(32))
                entries.push(rstd::move(value));
            else
                truncated = true;
        }
    };
    // A later retry can reuse successful child measurements from an interrupted update.
    rstd::collections::HashMap<UiId, Rc<Sample>> committed, staged;
    Sample *current {};

    void forget(UiId id) {
        committed.remove(id);
        staged.remove(id);
    }
    void publish() {
        auto samples = staged.values();
        while (auto sample = samples.next())
            committed.insert((**sample)->node, **sample);
        staged.clear();
    }
};

class DocumentLayoutDiagnostics {
    rstd::collections::BTreeMap<Index, UiId> conflicts_;
    detail::DocumentVector<LayoutDiagnostic> failures_ { detail::document_allocator() };
    mutable Option<detail::DocumentVector<LayoutDiagnostic>> combined_;
    Option<LayoutDiagnostic> rejection_;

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
    void clear_failures() {
        rejection_ = None();
        restore_failures(usize());
    }
    void refuse(UiId id, MeasureMode mode, ref<str> reason) {
        if (!rejection_)
            rejection_ = Some(LayoutDiagnostic { id, LayoutIssue::UnsupportedIntrinsic, "query"_str, reason, {}, query_axis(mode) });
        else if (!rejection_->axis)
            rejection_->axis = query_axis(mode);
    }
    void request(UiId id, Option<usize> child, Option<usize> modifier, Option<NodeStateKey> role) {
        if (rejection_ && !rejection_->requester) {
            rejection_->requester = Some(id);
            rejection_->child = child;
            rejection_->modifier = modifier;
            rejection_->role = role;
        }
    }
    void start_request() { rejection_ = None(); }
    auto rejection() const -> Option<LayoutDiagnostic> { return rejection_; }
    auto rejected() const -> bool {
        return !failures_.is_empty() && failures_[failures_.len() - usize(1)].issue == LayoutIssue::UnsupportedIntrinsic;
    }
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
