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
    using DocumentMeasureContext::DocumentMeasureContext;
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

struct DocumentCrossAlignment {
    Option<Alignment> horizontal, vertical;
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
