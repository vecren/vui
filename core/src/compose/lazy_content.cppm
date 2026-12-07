export module vui.compose:lazy_content;
import :element;
import :types;
import :callables;
import :lifecycle;
using rstd::rc::Rc;

export namespace vui::compose {
using namespace rstd::prelude;
using vui::compose::detail::make_composition_rc;

struct LazyItemAnimationOptions {
    Option<AnimationOptions> fade_in { Some(AnimationOptions { 180'000'000, AnimationEasing::EaseInOut }) };
    Option<AnimationOptions> placement { Some(AnimationOptions { 250'000'000, AnimationEasing::EaseInOut }) };
    Option<AnimationOptions> fade_out { Some(AnimationOptions { 180'000'000, AnimationEasing::EaseInOut }) };

    auto valid() const -> bool {
        return (!fade_in || fade_in->valid()) && (!placement || placement->valid()) && (!fade_out || fade_out->valid());
    }
};

struct LazyItemInfo {
    Option<Key> key;
    Option<Key> content_type;
    Option<LazyItemAnimationOptions> animation;
    Option<Scalar> fill_parent_max_width, fill_parent_max_height;
    // Change when a retained key's unmaterialized extent estimate is no longer valid.
    Option<Serial> measurement_revision;
};

struct LazyRangeDecoration {
    Color color;
    CornerRadii radii;
    bool extend_into_cross_padding {};
    Scalar trailing_outset {};
    friend auto operator==(const LazyRangeDecoration &, const LazyRangeDecoration &) -> bool = default;
};

struct LazyRangeSpec {
    Key key;
    Index start {}, end {};
    Option<LazyRangeDecoration> decoration;
    friend auto operator==(const LazyRangeSpec &, const LazyRangeSpec &) -> bool = default;
};

struct LazyGridSpanScope {
    Index max_line_span { 1 };
    Index max_current_line_span { 1 };
};

class LazyContent {
    using Builder = RemountContentFor<Index>;
    using Metadata = rstd::dyn<rstd::FnMut<LazyItemInfo(Index)>>;
    using Span = rstd::dyn<rstd::FnMut<Index(Index, LazyGridSpanScope)>>;

    struct Provider {
        Builder build;
        Option<Box<Metadata>> describe;
        Option<Box<Span>> span;
    };
    struct Interval {
        Index start, count;
        Rc<Provider> provider;
    };
    struct Data {
        Vec<Interval> intervals;
        Vec<Index> headers;
        Vec<LazyRangeSpec> ranges;
        Index count {};
        bool has_spans {};
    };
    Rc<Data> data_ { make_composition_rc<Data>() };

    auto writable_data() -> Data &;
    auto append(Index count, Builder, Option<Box<Metadata>>, Option<Box<Span>> = {}, bool sticky = false)
        -> ComposeResult<empty>;
    auto append_item(Builder, Option<Key>, Option<Key>, Index span, bool sticky, Option<LazyItemAnimationOptions>)
        -> ComposeResult<empty>;
    auto insert_range(usize position, LazyRangeSpec spec) -> ComposeResult<empty>;
    auto interval(Index index) const -> const Interval *;

    template <class F, class... A>
    static auto build_content(F &body, CompositionContext &context, A &&...args) -> Element {
        if constexpr (requires { body.evaluate(context, rstd::forward<A>(args)...); })
            return body.evaluate(context, rstd::forward<A>(args)...);
        else
            return compiler::evaluate_content(body, context, rstd::forward<A>(args)...);
    }

    template <class F>
    static auto single_builder(F body, Index index) -> Builder {
        return Builder::from_checked([body = rstd::move(body), index](CompositionContext &context, Index) mutable {
            if constexpr (compiler::RemountBody<F, Index> || rstd::mtp::same_as<F, Builder>)
                return build_content(body, context, Index(index));
            else
                return build_content(body, context);
        });
    }

    template <class T, class F>
    static auto snapshot_builder(state::ValueSnapshot<Vec<T>> data, F body) -> Builder {
        return Builder::from_checked([data, body = rstd::move(body)](CompositionContext &context, Index index) mutable {
            return build_content(body, context, data.value()[usize(index)]);
        });
    }

    static auto indexed_builder(Builder body) -> Builder { return body; }
    template <class F>
    static auto indexed_builder(F body) -> Builder { return Builder::from_checked(rstd::move(body)); }

  public:
    auto count() const -> Index { return data_->count; }
    auto identity() const -> const void * { return data_.get(); }
    auto has_spans() const -> bool { return data_->has_spans; }
    auto describe(Index index) const -> LazyItemInfo;
    // Half-open item intervals in declaration order, with enclosing ranges first.
    auto ranges() const & -> slice<LazyRangeSpec> { return data_->ranges.as_slice(); }
    auto ranges() const && -> slice<LazyRangeSpec> = delete;
    // A span of zero occupies the entire line.
    auto span(Index index, LazyGridSpanScope scope) const -> Index;
    auto build(Index index, CompositionContext &context) const -> Element;
    auto header_before(Index index) const -> Option<Index>;
    auto header_after(Index index) const -> Option<Index>;

    auto item(RemountContent content, Option<Key> key = {}, Option<Key> content_type = {}, Index span = 1,
              Option<LazyItemAnimationOptions> animation = {}) -> ComposeResult<empty>;
    auto sticky_header(RemountContent content, Option<Key> key = {}, Option<Key> content_type = {},
                       Option<LazyItemAnimationOptions> animation = {}) -> ComposeResult<empty>;

    template <class F>
    auto range(Key key, F build, Option<LazyRangeDecoration> decoration = {}) -> ComposeResult<empty> {
        if (decoration && (!decoration->color.valid() || !decoration->radii.valid() ||
                           !finite(decoration->trailing_outset) || decoration->trailing_outset < 0))
            return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
        const auto position = data_->ranges.len();
        const auto start = count();
        ComposeResult<empty> result = build(*this);
        if (result.is_err())
            return result;
        return insert_range(position, { rstd::move(key), start, count(), rstd::move(decoration) });
    }

    template <class F>
        requires compiler::RemountBody<F>
    auto item([[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.remount.v1")]] F content, Option<Key> key = {},
              Option<Key> content_type = {}, Index span = 1, Option<LazyItemAnimationOptions> animation = {})
        -> ComposeResult<empty> {
        return append_item(single_builder(rstd::move(content), count()), rstd::move(key), rstd::move(content_type), span, false, animation);
    }

    template <class F>
        requires (compiler::RemountBody<F, Index> || compiler::RemountBody<F> || rstd::mtp::same_as<F, Builder>)
    auto sticky_header([[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.remount.v1")]] F content, Option<Key> key = {},
                       Option<Key> content_type = {}, Option<LazyItemAnimationOptions> animation = {})
        -> ComposeResult<empty> {
        return append_item(single_builder(rstd::move(content), count()), rstd::move(key), rstd::move(content_type), 0, true, animation);
    }

    template <class F>
        requires (compiler::RemountBody<F, Index> || rstd::mtp::same_as<F, Builder>)
    auto items(Index count, [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.remount.v1")]] F content) -> ComposeResult<empty> {
        if (!count)
            return Ok(empty {});
        return append(count, indexed_builder(rstd::move(content)), {});
    }

    template <class F, class M>
        requires (compiler::RemountBody<F, Index> || rstd::mtp::same_as<F, Builder>)
    auto items(Index count, [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.remount.v1")]] F content, M metadata)
        -> ComposeResult<empty> {
        if (!count)
            return Ok(empty {});
        return append(count, indexed_builder(rstd::move(content)), Some(Box<Metadata>::make(rstd::move(metadata))));
    }

    template <class F, class M, class S>
        requires (compiler::RemountBody<F, Index> || rstd::mtp::same_as<F, Builder>)
    auto items(Index count, [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.remount.v1")]] F content, M metadata, S span)
        -> ComposeResult<empty> {
        if (!count)
            return Ok(empty {});
        return append(count, indexed_builder(rstd::move(content)), Some(Box<Metadata>::make(rstd::move(metadata))), Some(Box<Span>::make(rstd::move(span))));
    }

    template <class T, class F, class M>
        requires (compiler::RemountBody<F, const T &> || rstd::mtp::same_as<F, RemountContentFor<const T &>>)
    auto items([[clang::annotate("vui.compose.remount.data.v1")]] state::ValueSnapshot<Vec<T>> data,
               [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.remount.v1")]] F content, M metadata)
        -> ComposeResult<empty> {
        const auto size = data.value().len();
        if (size > usize(~Index {}))
            return Err(ComposeError(ComposeStage::Limit));
        if (size == usize())
            return Ok(empty {});
        auto describe = Box<Metadata>::make([data, metadata = rstd::move(metadata)](Index index) mutable {
            return metadata(data.value()[usize(index)]);
        });
        return append(Index(size.to_primitive()), snapshot_builder(data, rstd::move(content)), Some(rstd::move(describe)));
    }

    template <class T, class F, class M, class S>
        requires (compiler::RemountBody<F, const T &> || rstd::mtp::same_as<F, RemountContentFor<const T &>>)
    auto items([[clang::annotate("vui.compose.remount.data.v1")]] state::ValueSnapshot<Vec<T>> data,
               [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.remount.v1")]] F content, M metadata,
               S span) -> ComposeResult<empty> {
        const auto size = data.value().len();
        if (size > usize(~Index {}))
            return Err(ComposeError(ComposeStage::Limit));
        if (size == usize())
            return Ok(empty {});
        auto describe = Box<Metadata>::make([data, metadata = rstd::move(metadata)](Index index) mutable {
            return metadata(data.value()[usize(index)]);
        });
        auto measure_span =
            Box<Span>::make([data, span = rstd::move(span)](Index index, LazyGridSpanScope scope) mutable {
                return span(data.value()[usize(index)], scope);
            });
        return append(Index(size.to_primitive()), snapshot_builder(data, rstd::move(content)), Some(rstd::move(describe)), Some(rstd::move(measure_span)));
    }

    template <class T, class F>
        requires (compiler::RemountBody<F, const T &> || rstd::mtp::same_as<F, RemountContentFor<const T &>>)
    auto items([[clang::annotate("vui.compose.remount.data.v1")]] state::ValueSnapshot<Vec<T>> data,
               [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.remount.v1")]] F content)
        -> ComposeResult<empty> {
        const auto size = data.value().len();
        if (size > usize(~Index {}))
            return Err(ComposeError(ComposeStage::Limit));
        if (size == usize())
            return Ok(empty {});
        return append(Index(size.to_primitive()), snapshot_builder(data, rstd::move(content)), {});
    }
};

} // namespace vui::compose

namespace vui::compose {
auto nearby_lazy_index(const LazyContent &content, Index index, const Option<Key> &key) -> Option<Index>;
}
