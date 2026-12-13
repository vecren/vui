export module vui.compose:lazy_content;
import :element;
import :types;
import vui;
import :callables;
using rstd::rc::Rc;

export namespace vui::compose {
using namespace rstd::prelude;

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

class LazyListScope;

template <class F>
concept LazyListDeclaration = requires(F &body, LazyListScope &scope) {
    { body(scope) } -> rstd::mtp::same_as<void>;
};

struct LazyItemOptions {
    Option<Key> key, content_type;
    Index span { 1 };
    Option<LazyItemAnimationOptions> animation;
    Option<Scalar> fill_parent_max_width, fill_parent_max_height;
    Option<Serial> measurement_revision;
};

template <class A>
struct LazyItemsOptions {
    OptionalAction<Key(A)> key, content_type;
    OptionalAction<Index(A, LazyGridSpanScope)> span;
    Option<LazyItemAnimationOptions> animation;
    Option<Scalar> fill_parent_max_width, fill_parent_max_height;
    OptionalAction<Serial(A)> measurement_revision;

    auto has_metadata() const -> bool {
        return key || content_type || animation || fill_parent_max_width || fill_parent_max_height || measurement_revision;
    }

    auto operator()(A value) const -> LazyItemInfo {
        return { key ? Some((*key)(value)) : None<Key>(),
                 content_type ? Some((*content_type)(value)) : None<Key>(),
                 animation,
                 fill_parent_max_width,
                 fill_parent_max_height,
                 measurement_revision ? Some((*measurement_revision)(value)) : None<Serial>() };
    }
};

namespace detail {
template <class F, class... A>
concept LazyFactory = compiler::RemountBody<F, A...> || rstd::mtp::same_as<F, RemountContentFor<A...>>;

template <class T, class A>
auto lazy_sequence(const state::ValueSnapshot<Vec<T, A>> &data) -> const Vec<T, A> & {
    return data.value();
}

template <class Sequence>
auto lazy_sequence(const Rc<const Sequence> &data) -> const Sequence & {
    return *data;
}

template <class D>
using LazyValue = decltype(lazy_sequence(rstd::mtp::declval<const D &>())[usize()]);

template <class D>
concept LazyData = requires(const D &data) {
    { lazy_sequence(data).len() } -> rstd::mtp::same_as<usize>;
    requires rstd::mtp::is_ref_lv<LazyValue<D>> && rstd::mtp::is_const<rstd::mtp::rm_ref<LazyValue<D>>>;
};

template <class F, class D>
concept LazyDataFactory = LazyData<D> && (LazyFactory<F, LazyValue<D>> || LazyFactory<F, Index, LazyValue<D>>);
}

class LazyContent {
    friend class LazyListScope;
    using Builder = RemountContentFor<Index>;
    using Metadata = rstd::dyn<rstd::FnMut<LazyItemInfo(Index)>>;
    using Span = rstd::dyn<rstd::FnMut<Index(Index, LazyGridSpanScope)>>;

    struct Provider;
    struct Interval;
    struct Data;
    Rc<Data> data_;

    auto writable_data() -> Data &;
    auto append(Index count, Builder, Option<Box<Metadata>>, Option<Box<Span>> = {}, bool sticky = false)
        -> ComposeResult<empty>;
    auto append_item(Builder, LazyItemInfo, Index span, bool sticky) -> ComposeResult<empty>;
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

    template <class D, class F>
    static auto items_builder(D data, F body) -> Builder {
        if constexpr (rstd::mtp::same_as<D, Index>) {
            if constexpr (rstd::mtp::same_as<F, Builder>)
                return body;
            else
                return Builder::from_checked(rstd::move(body));
        } else {
            return Builder::from_checked([data = rstd::move(data), body = rstd::move(body)](
                                             CompositionContext &context,
                                             Index index) mutable {
                const auto &item = item_at(data, index);
                if constexpr (detail::LazyFactory<F, Index, detail::LazyValue<D>>)
                    return build_content(body, context, Index(index), item);
                else
                    return build_content(body, context, item);
            });
        }
    }

    template <class D>
    static auto item_at(const D &data, Index index) -> decltype(auto) {
        if constexpr (rstd::mtp::same_as<D, Index>)
            return index;
        else
            return detail::lazy_sequence(data)[usize(index)];
    }

    template <class D, class F, class M = empty, class S = empty>
    auto append_items(D data, F body, M metadata = {}, S span = {}) -> ComposeResult<empty> {
        Index count;
        if constexpr (rstd::mtp::same_as<D, Index>) {
            count = data;
        } else {
            if constexpr (requires { bool(data); })
                if (!data)
                    return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
            const auto length = detail::lazy_sequence(data).len();
            if (length > usize(~Index {}))
                return Err(ComposeError(ComposeStage::Limit));
            count = Index(length.to_primitive());
        }
        if (!count)
            return Ok(empty {});

        Option<Box<Metadata>> describe;
        Option<Box<Span>> measure;
        if constexpr (!rstd::mtp::same_as<M, empty>)
            describe = Some(Box<Metadata>::make([data, metadata = rstd::move(metadata)](Index index) mutable -> LazyItemInfo {
                return metadata(item_at(data, index));
            }));
        if constexpr (!rstd::mtp::same_as<S, empty>)
            measure = Some(Box<Span>::make([data, span = rstd::move(span)](Index index, LazyGridSpanScope scope) mutable -> Index {
                return span(item_at(data, index), scope);
            }));
        return append(count, items_builder(rstd::move(data), rstd::move(body)), rstd::move(describe), rstd::move(measure));
    }

  public:
    LazyContent();
    template <LazyListDeclaration F>
    LazyContent([[clang::annotate("vui.compose.declaration.v1")]] F &&body,
                rstd::source_location source = rstd::source_location::current());
    LazyContent(const LazyContent &);
    LazyContent(LazyContent &&) noexcept;
    auto operator=(const LazyContent &) -> LazyContent &;
    auto operator=(LazyContent &&) noexcept -> LazyContent &;
    ~LazyContent();

    auto count() const -> Index;
    auto identity() const -> const void *;
    auto has_spans() const -> bool;
    auto describe(Index index) const -> LazyItemInfo;
    // Half-open item intervals in declaration order, with enclosing ranges first.
    auto ranges() const & -> slice<LazyRangeSpec>;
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
    auto range(Key key, [[clang::annotate("vui.compose.declaration.v1")]] F build,
               Option<LazyRangeDecoration> decoration = {}) -> ComposeResult<empty> {
        if (decoration && (!decoration->color.valid() || !decoration->radii.valid() ||
                           !finite(decoration->trailing_outset) || decoration->trailing_outset < 0))
            return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
        const auto position = ranges().len();
        const auto start = count();
        ComposeResult<empty> result = build(*this);
        if (result.is_err())
            return result;
        return insert_range(position, { rstd::move(key), start, count(), rstd::move(decoration) });
    }

    template <class F>
        requires detail::LazyFactory<F>
    auto item([[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2"),
                clang::annotate("vui.compose.remount.v1")]] F content,
              Option<Key> key = {},
              Option<Key> content_type = {}, Index span = 1, Option<LazyItemAnimationOptions> animation = {})
        -> ComposeResult<empty> {
        return append_item(single_builder(rstd::move(content), count()),
                           { rstd::move(key), rstd::move(content_type), animation },
                           span,
                           false);
    }

    template <class F>
        requires(detail::LazyFactory<F, Index> || detail::LazyFactory<F>)
    auto sticky_header([[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2"),
                         clang::annotate("vui.compose.remount.v1")]] F content,
                       Option<Key> key = {}, Option<Key> content_type = {}, Option<LazyItemAnimationOptions> animation = {})
        -> ComposeResult<empty> {
        return append_item(single_builder(rstd::move(content), count()),
                           { rstd::move(key), rstd::move(content_type), animation },
                           0,
                           true);
    }

    template <class F, class M = empty, class S = empty>
        requires detail::LazyFactory<F, Index>
    auto items(Index count,
               [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2"),
                 clang::annotate("vui.compose.remount.v1")]] F content,
               [[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] M metadata = {},
               [[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] S span = {})
        -> ComposeResult<empty> {
        return append_items(count, rstd::move(content), rstd::move(metadata), rstd::move(span));
    }

    template <class D, class F, class M = empty, class S = empty>
        requires detail::LazyDataFactory<F, D>
    auto items([[clang::annotate("vui.compose.remount.data.v1")]] D data,
               [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2"),
                 clang::annotate("vui.compose.remount.v1")]] F content,
               [[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] M metadata = {},
               [[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] S span = {})
        -> ComposeResult<empty> {
        return append_items(rstd::move(data), rstd::move(content), rstd::move(metadata), rstd::move(span));
    }
};

class LazyListScope {
    friend class LazyContent;
    LazyContent &content_;
    explicit LazyListScope(LazyContent &content) : content_(content) {}

    template <class F>
    void add_item(F content, LazyItemInfo info, Index span, bool sticky, rstd::source_location source) {
        auto builder = LazyContent::single_builder(rstd::move(content), count());
        require(content_.append_item(rstd::move(builder), rstd::move(info), span, sticky), source);
    }

    template <class D, class A, class F>
    void add_items(D data, LazyItemsOptions<A> options, F content, rstd::source_location source) {
        if (options.animation && !options.animation->valid())
            fail(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)), source);
        auto span = rstd::move(options.span).into_option();
        auto add = [&](auto metadata) {
            if (span)
                return content_.append_items(rstd::move(data), rstd::move(content), rstd::move(metadata), rstd::move(*span));
            return content_.append_items(rstd::move(data), rstd::move(content), rstd::move(metadata));
        };
        require(options.has_metadata() ? add(rstd::move(options)) : add(empty {}), source);
    }

    template <class F>
    void add_range(Key key, Option<LazyRangeDecoration> decoration, F &body, rstd::source_location source) {
        require(content_.range(rstd::move(key), [&](LazyContent &) -> ComposeResult<empty> {
            body(*this);
            return Ok(empty {});
        },
                               rstd::move(decoration)),
                source);
    }

  public:
    LazyListScope(const LazyListScope &) = delete;
    auto operator=(const LazyListScope &) -> LazyListScope & = delete;

    auto count() const -> Index { return content_.count(); }

    template <class F>
        requires detail::LazyFactory<F>
    void item([[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2"),
                clang::annotate("vui.compose.remount.v1")]] F content,
              rstd::source_location source = rstd::source_location::current()) {
        add_item(rstd::move(content), {}, 1, false, source);
    }
    template <class F>
        requires detail::LazyFactory<F>
    void item(LazyItemOptions options,
              [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2"),
                clang::annotate("vui.compose.remount.v1")]] F content,
              rstd::source_location source = rstd::source_location::current()) {
        add_item(rstd::move(content),
                 { rstd::move(options.key), rstd::move(options.content_type), options.animation, options.fill_parent_max_width, options.fill_parent_max_height, options.measurement_revision },
                 options.span,
                 false,
                 source);
    }

    template <class F>
        requires(detail::LazyFactory<F, Index> || detail::LazyFactory<F>)
    void sticky_header([[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2"),
                         clang::annotate("vui.compose.remount.v1")]] F content,
                       rstd::source_location source = rstd::source_location::current()) {
        add_item(rstd::move(content), {}, 0, true, source);
    }
    template <class F>
        requires(detail::LazyFactory<F, Index> || detail::LazyFactory<F>)
    void sticky_header(LazyItemInfo options,
                       [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2"),
                         clang::annotate("vui.compose.remount.v1")]] F content,
                       rstd::source_location source = rstd::source_location::current()) {
        add_item(rstd::move(content), rstd::move(options), 0, true, source);
    }

    template <class F>
        requires detail::LazyFactory<F, Index>
    void items(Index count,
               [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2"),
                 clang::annotate("vui.compose.remount.v1")]] F content,
               rstd::source_location source = rstd::source_location::current()) {
        require(content_.append_items(count, rstd::move(content)), source);
    }
    template <class F>
        requires detail::LazyFactory<F, Index>
    void items(Index count, LazyItemsOptions<Index> options,
               [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2"),
                 clang::annotate("vui.compose.remount.v1")]] F content,
               rstd::source_location source = rstd::source_location::current()) {
        add_items(count, rstd::move(options), rstd::move(content), source);
    }

    template <class D, class F>
        requires detail::LazyDataFactory<F, D>
    void items([[clang::annotate("vui.compose.remount.data.v1")]] D data,
               [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2"),
                 clang::annotate("vui.compose.remount.v1")]] F content,
               rstd::source_location source = rstd::source_location::current()) {
        require(content_.append_items(rstd::move(data), rstd::move(content)), source);
    }
    template <class D, class F>
        requires detail::LazyDataFactory<F, D>
    void items([[clang::annotate("vui.compose.remount.data.v1")]] D data,
               LazyItemsOptions<detail::LazyValue<D>> options,
               [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2"),
                 clang::annotate("vui.compose.remount.v1")]] F content,
               rstd::source_location source = rstd::source_location::current()) {
        add_items(rstd::move(data), rstd::move(options), rstd::move(content), source);
    }

    template <LazyListDeclaration F>
    void range(Key key, [[clang::annotate("vui.compose.declaration.v1")]] F &&body,
               rstd::source_location source = rstd::source_location::current()) {
        add_range(rstd::move(key), {}, body, source);
    }
    template <LazyListDeclaration F>
    void range(Key key, Option<LazyRangeDecoration> decoration,
               [[clang::annotate("vui.compose.declaration.v1")]] F &&body,
               rstd::source_location source = rstd::source_location::current()) {
        add_range(rstd::move(key), rstd::move(decoration), body, source);
    }
};

template <LazyListDeclaration F>
LazyContent::LazyContent(F &&body, rstd::source_location source) : LazyContent() {
    LazyListScope scope(*this);
    try {
        body(scope);
    } catch (ComposeError &error) {
        fail(rstd::move(error), source);
    }
}

template <LazyListDeclaration F>
auto lazy_content([[clang::annotate("vui.compose.declaration.v1")]] F &&body,
                  rstd::source_location source = rstd::source_location::current()) -> LazyContent {
    return LazyContent(rstd::forward<F>(body), source);
}

} // namespace vui::compose

namespace vui::compose {
auto nearby_lazy_index(const LazyContent &content, Index index, const Option<Key> &key) -> Option<Index>;
}
