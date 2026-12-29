export module vui:text.links;
import vectext;
import :types;
import :memory;
using namespace rstd::prelude;

export namespace vui {
struct TextLinkSpan {
    TextRange range;
    Serial id {};
    auto operator==(const TextLinkSpan &) const -> bool = default;
};

struct VisibleTextLink {
    Serial id;
    TextRange visible_range;
    String label;
    Vec<TextRangeBox> boxes;

    auto operator==(const VisibleTextLink &other) const -> bool {
        return id == other.id && visible_range == other.visible_range && label.as_str() == other.label.as_str() &&
               boxes.as_slice() == other.boxes.as_slice();
    }
};

class TextLinkProjection {
  public:
    using HitTest = Box<rstd::dyn<rstd::Fn<Option<Serial>(Point)>>, rstd::alloc::SharedAllocator>;

  private:
    struct Data {
        Vec<VisibleTextLink> links;
        Option<HitTest> hit_test;
    };
    using Storage = rstd::sync::Arc<Data>;
    Option<Storage> data_;
    bool selectable_ {};
    explicit TextLinkProjection(Vec<VisibleTextLink> links, Option<HitTest> hit_test = None())
        : data_(Some(Storage::make_in(memory_allocator(MemoryKind::Text), Data { rstd::move(links), rstd::move(hit_test) }))) {}
    friend class TextLinks;

  public:
    TextLinkProjection() = default;
    TextLinkProjection(const TextLinkProjection &other) : data_(other.data_.clone()), selectable_(other.selectable_) {}
    TextLinkProjection(TextLinkProjection &&) = default;
    auto operator=(TextLinkProjection other) -> TextLinkProjection & {
        data_ = rstd::move(other.data_);
        selectable_ = other.selectable_;
        return *this;
    }
    auto selectable() const -> bool { return selectable_; }
    // A custom hit test owns the immutable layout for these regions and returns an occurrence ID.
    static auto from_regions(Vec<VisibleTextLink> links, bool selectable = false, Option<HitTest> hit_test = None())
        -> Result<TextLinkProjection, TextError> {
        rstd::collections::HashSet<Serial> ids;
        for (const auto &link : links) {
            if (link.boxes.is_empty() || !ids.insert(link.id))
                return Err(TextError::InvalidValue);
            for (const auto &box : link.boxes)
                if (!box.bounds.valid() || !finite(box.baseline))
                    return Err(TextError::InvalidValue);
        }
        auto projection = links.is_empty() ? TextLinkProjection {} : TextLinkProjection(rstd::move(links), rstd::move(hit_test));
        projection.selectable_ = selectable;
        return Ok(rstd::move(projection));
    }
    auto links() const -> slice<VisibleTextLink> {
        return data_ ? (*data_)->links.as_slice() : slice<VisibleTextLink> {};
    }
    // Plain text rejects ambiguous overlaps. A layout with paint order can resolve them.
    auto hit(Point point) const -> Option<Serial> {
        if (data_ && (*data_)->hit_test)
            return (**(*data_)->hit_test)(point);
        Option<Serial> result;
        for (const auto &link : links()) {
            for (const auto &box : link.boxes) {
                if (!box.bounds.contains({ point.x, point.y }))
                    continue;
                if (result)
                    return None();
                result = Some(Serial(link.id));
                break;
            }
        }
        return result;
    }
    auto operator==(const TextLinkProjection &other) const -> bool {
        if (selectable_ != other.selectable_)
            return false;
        if (!data_ || !other.data_)
            return !data_ && !other.data_;
        return Storage::ptr_eq(*data_, *other.data_) ||
               (!(*data_)->hit_test && !(*other.data_)->hit_test && links() == other.links());
    }
};

class TextLinks {
    struct Data {
        String text;
        MemoryVector<TextLinkSpan> spans;
        Data(ref<str> text, MemoryVector<TextLinkSpan> spans) : text(String::make(text)), spans(rstd::move(spans)) {}
    };
    using Storage = rstd::sync::Arc<Data>;
    Option<Storage> data_;
    TextLinks(ref<str> text, MemoryVector<TextLinkSpan> spans)
        : data_(Some(Storage::make_in(memory_allocator(MemoryKind::Text), text, rstd::move(spans)))) {}

  public:
    TextLinks() = default;
    TextLinks(const TextLinks &other) : data_(other.data_.clone()) {}
    TextLinks(TextLinks &&) = default;
    auto operator=(TextLinks other) -> TextLinks & {
        data_ = rstd::move(other.data_);
        return *this;
    }
    static auto create(ref<str> text, slice<TextLinkSpan> spans) -> Result<TextLinks, TextError> {
        if (text->len() > usize(~Index {}))
            return Err(TextError::InvalidValue);
        rstd::collections::HashSet<Serial> ids;
        Index end {};
        for (auto span : spans) {
            if (span.range.start < end || span.range.start >= span.range.end || usize(span.range.end) > text->len() ||
                !text->is_char_boundary(usize(span.range.start)) || !text->is_char_boundary(usize(span.range.end)) ||
                !ids.insert(span.id))
                return Err(TextError::InvalidValue);
            end = span.range.end;
        }
        if (spans.is_empty())
            return Ok(TextLinks {});
        auto owned = MemoryVector<TextLinkSpan>::with_capacity_in(spans.len(), memory_allocator(MemoryKind::Text));
        owned.extend_from_slice(spans);
        return Ok(TextLinks(text, rstd::move(owned)));
    }
    auto spans() const -> slice<TextLinkSpan> { return data_ ? (*data_)->spans.as_slice() : slice<TextLinkSpan> {}; }
    auto matches(ref<str> text) const -> bool { return !data_ || (*data_)->text.as_str() == text; }

    auto project(const TextLayout &layout) const -> Result<TextLinkProjection, TextError> {
        if (!matches(layout.text()))
            return Err(TextError::InvalidValue);
        Vec<VisibleTextLink> result;
        auto hidden = layout.hidden_range();
        for (const auto &span : spans()) {
            if (hidden && span.range.start >= hidden->start)
                break;
            auto range = span.range;
            auto extends_into_hidden = hidden && hidden->start < range.end;
            if (extends_into_hidden)
                range.end = hidden->start;
            auto boxes = layout.range_boxes(range);
            if (boxes.is_err())
                return Err(boxes.unwrap_err());
            auto placed = rstd::move(boxes).unwrap();
            if (placed.is_empty())
                continue;
            // A truncation mark continues a partially visible link only on that same text line.
            if (extends_into_hidden) {
                const auto last_link_line = placed.last().unwrap()->line;
                const auto &line = layout.lines()[usize(last_link_line)];
                for (Index i = line.glyph_start; i < line.glyph_end; ++i) {
                    const auto &glyph = layout.glyphs()[usize(i)];
                    if (!glyph.synthetic || !glyph.drawable)
                        continue;
                    auto pen = glyph.position.x - glyph.x_offset;
                    auto end = pen + glyph.advance;
                    auto left = rstd::cmp::min(pen, end), right = rstd::cmp::max(pen, end);
                    vectext::Rect bounds { left, line.logical.y, right - left, line.logical.height };
                    if (!bounds.valid())
                        return Err(TextError::Layout);
                    if (bounds.width > 0 && bounds.height > 0)
                        placed.push({ last_link_line, bounds, line.baseline });
                }
            }
            auto label = layout.text()[rstd::iter::Range<usize>(usize(span.range.start), usize(span.range.end))];
            result.push({ span.id, range, String::make(label), rstd::move(placed) });
        }
        if (result.is_empty())
            return Ok(TextLinkProjection {});
        return Ok(TextLinkProjection(rstd::move(result)));
    }
    auto operator==(const TextLinks &other) const -> bool {
        if (!data_ || !other.data_)
            return !data_ && !other.data_;
        return Storage::ptr_eq(*data_, *other.data_) ||
               ((*data_)->text == (*other.data_)->text && spans() == other.spans());
    }
};
} // namespace vui
