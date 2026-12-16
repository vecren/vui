export module vui:layout.padding;
import :types;
import :state.graph;
using namespace rstd::prelude;

export namespace vui {
class PaddingValues {
    struct Source {
        Option<state::Value<Insets>> value;
    };
    Insets fixed_;
    rstd::rc::Rc<Source> source_;
    friend class PaddingContext;

  public:
    PaddingValues() = default;
    explicit PaddingValues(Insets value) : fixed_(value) {}
    explicit PaddingValues(state::Value<Insets> value)
        : source_(rstd::rc::make_rc<Source>(Source { Some(rstd::move(value)) })) {}

    // A layout supplies this key's value only while measuring its content subtree.
    static auto measured() -> PaddingValues {
        PaddingValues result;
        result.source_ = rstd::rc::make_rc<Source>();
        return result;
    }
    auto is_measured() const -> bool { return source_ && !source_.get()->value; }
    friend auto operator==(const PaddingValues &a, const PaddingValues &b) noexcept -> bool {
        if (!a.source_ || !b.source_)
            return !a.source_ && !b.source_ && a.fixed_ == b.fixed_;
        return a.source_.get() == b.source_.get() ||
               (a.source_.get()->value && b.source_.get()->value && a.source_.get()->value->id() == b.source_.get()->value->id());
    }
};

class PaddingContext {
  public:
    virtual ~PaddingContext() = default;
    virtual auto consumed_window_insets() const -> Insets { return {}; }
    virtual auto measured_padding(const PaddingValues &) const -> Option<Insets> { return None(); }

    auto resolve_padding(const PaddingValues &padding) const -> Result<Insets, UiError> {
        auto value = padding.fixed_;
        if (padding.is_measured()) {
            auto measured = measured_padding(padding);
            if (!measured)
                return Err(UiError::InvalidValue);
            value = *measured;
        } else if (padding.source_) {
            auto snapshot = state::read(*padding.source_.get()->value);
            if (snapshot.is_err())
                return Err(UiError::InvalidValue);
            value = snapshot->value();
        }
        if (!value.valid_padding())
            return Err(UiError::InvalidValue);
        return Ok(value);
    }
};
}
