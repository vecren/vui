module vui.compose;
import :lazy_content;
import :types;
import :lifecycle;

using namespace rstd::prelude;
using vui::compose::detail::make_composition_rc;

namespace vui::compose {
struct LazyContent::Provider {
    Builder build;
    Option<Box<Metadata>> describe;
    Option<Box<Span>> span;
};
struct LazyContent::Interval {
    Index start, count;
    Rc<Provider> provider;
};
struct LazyContent::Data {
    Vec<Interval> intervals;
    Vec<Index> headers;
    Vec<LazyRangeSpec> ranges;
    Index count {};
    bool has_spans {};
};

LazyContent::LazyContent() : data_(make_composition_rc<Data>()) {}
LazyContent::LazyContent(const LazyContent &) = default;
LazyContent::LazyContent(LazyContent &&) noexcept = default;
auto LazyContent::operator=(const LazyContent &) -> LazyContent & = default;
auto LazyContent::operator=(LazyContent &&) noexcept -> LazyContent & = default;
LazyContent::~LazyContent() = default;

auto LazyContent::count() const -> Index { return data_->count; }
auto LazyContent::identity() const -> const void * { return data_.get(); }
auto LazyContent::has_spans() const -> bool { return data_->has_spans; }
auto LazyContent::ranges() const & -> slice<LazyRangeSpec> { return data_->ranges.as_slice(); }

auto nearby_lazy_index(const LazyContent &content, Index index, const Option<Key> &key) -> Option<Index> {
    if (!key)
        return index < content.count() ? Some(Index(index)) : None<Index>();
    if (!content.count())
        return None();
    if (index >= content.count())
        index = content.count() - 1;
    if (content.describe(index).key == key)
        return Some(Index(index));
    constexpr Index neighborhood = 128;
    for (Index distance = 1; distance <= neighborhood; ++distance) {
        if (distance <= index && content.describe(index - distance).key == key)
            return Some(index - distance);
        if (distance < content.count() - index && content.describe(index + distance).key == key)
            return Some(index + distance);
    }
    return None();
}

auto LazyContent::writable_data() -> Data & {
    if (!data_.is_unique()) {
        const auto &old = *data_;
        data_ = make_composition_rc<Data>(
            Data { Vec<Interval>::from(old.intervals.as_slice()), Vec<Index>::from(old.headers.as_slice()), Vec<LazyRangeSpec>::from(old.ranges.as_slice()), old.count, old.has_spans });
    }
    return *data_.get();
}

auto LazyContent::insert_range(usize position, LazyRangeSpec spec) -> ComposeResult<empty> {
    if (position > data_->ranges.len() || spec.start > spec.end)
        return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
    for (const auto &range : data_->ranges)
        if (range.key == spec.key)
            return Err(ComposeError(ComposeStage::Key));
    writable_data().ranges.insert(position, rstd::move(spec));
    return Ok(empty {});
}

auto LazyContent::append(Index count, Builder build, Option<Box<Metadata>> describe, Option<Box<Span>> span,
                         bool sticky) -> ComposeResult<empty> {
    if (count > ~Index {} - data_->count)
        return Err(ComposeError(ComposeStage::Limit, Some(UiError::Limit)));
    auto &data = writable_data();
    if (sticky)
        data.headers.push(Index(data.count));
    data.has_spans |= span.is_some();
    auto provider = make_composition_rc<Provider>(Provider { rstd::move(build), rstd::move(describe), rstd::move(span) });
    data.intervals.push({ data.count, count, rstd::move(provider) });
    data.count += count;
    return Ok(empty {});
}

auto LazyContent::interval(Index index) const -> const Interval * {
    if (index >= count())
        return nullptr;
    const auto &intervals = data_->intervals;
    auto first = usize(), last = intervals.len();
    while (first < last) {
        const auto middle = first + (last - first) / usize(2);
        const auto &entry = intervals[middle];
        if (index < entry.start)
            last = middle;
        else if (index >= entry.start + entry.count)
            first = middle + usize(1);
        else
            return &entry;
    }
    return nullptr;
}

auto LazyContent::describe(Index index) const -> LazyItemInfo {
    const auto *entry = interval(index);
    if (!entry || !entry->provider->describe)
        return {};
    auto provider = entry->provider.clone();
    return (**provider.get()->describe)(index - entry->start);
}

auto LazyContent::span(Index index, LazyGridSpanScope scope) const -> Index {
    const auto *entry = interval(index);
    if (!entry || !entry->provider->span)
        return 1;
    auto provider = entry->provider.clone();
    return (**provider.get()->span)(index - entry->start, scope);
}

auto LazyContent::build(Index index, CompositionContext &context) const -> Element {
    const auto *entry = interval(index);
    if (!entry)
        fail(ComposeError(ComposeStage::Evaluation, Some(UiError::InvalidValue)));
    auto provider = entry->provider.clone();
    return provider->build.evaluate(context, index - entry->start);
}

auto LazyContent::header_after(Index index) const -> Option<Index> {
    const auto &headers = data_->headers;
    auto first = usize(), last = headers.len();
    while (first < last) {
        auto middle = first + (last - first) / usize(2);
        if (headers[middle] <= index)
            first = middle + usize(1);
        else
            last = middle;
    }
    return first < headers.len() ? Some(Index(headers[first])) : None<Index>();
}

auto LazyContent::header_before(Index index) const -> Option<Index> {
    const auto &headers = data_->headers;
    auto first = usize(), last = headers.len();
    while (first < last) {
        auto middle = first + (last - first) / usize(2);
        if (headers[middle] <= index)
            first = middle + usize(1);
        else
            last = middle;
    }
    return first != usize() ? Some(Index(headers[first - usize(1)])) : None<Index>();
}

auto LazyContent::append_item(Builder build, LazyItemInfo info, Index span, bool sticky) -> ComposeResult<empty> {
    if (info.animation && !info.animation->valid())
        return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
    auto describe = Box<Metadata>::make([info = rstd::move(info)](Index) -> LazyItemInfo {
        return { info.key ? Some(Key(*info.key)) : None<Key>(),
                 info.content_type ? Some(Key(*info.content_type)) : None<Key>(),
                 info.animation,
                 info.fill_parent_max_width,
                 info.fill_parent_max_height,
                 info.measurement_revision };
    });
    Option<Box<Span>> grid_span;
    if (span != 1)
        grid_span = Some(Box<Span>::make([span](Index, LazyGridSpanScope) {
            return span;
        }));
    return append(1, rstd::move(build), Some(rstd::move(describe)), rstd::move(grid_span), sticky);
}

auto LazyContent::item(RemountContent content, Option<Key> key, Option<Key> content_type, Index span,
                       Option<LazyItemAnimationOptions> animation) -> ComposeResult<empty> {
    return append_item(single_builder(rstd::move(content), count()),
                       { rstd::move(key), rstd::move(content_type), animation },
                       span,
                       false);
}

auto LazyContent::sticky_header(RemountContent content, Option<Key> key, Option<Key> content_type,
                                Option<LazyItemAnimationOptions> animation) -> ComposeResult<empty> {
    return append_item(single_builder(rstd::move(content), count()),
                       { rstd::move(key), rstd::move(content_type), animation },
                       0,
                       true);
}
} // namespace vui::compose
