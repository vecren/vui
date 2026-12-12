module vui;
import :text.edit;
import :memory;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::cmp::min;
using rstd::rc::Rc;

namespace vui {
namespace {
auto edit_error(TextError error) -> TextEditError { return { Some(error), {} }; }
auto edit_error(state::StateError error) -> TextEditError { return { {}, Some(error) }; }
auto utf16_width(rstd::Char scalar) -> Index { return scalar.to_primitive() > 0xffff ? 2 : 1; }

auto utf16_units(ref<str> text) -> Index {
    Index units {};
    for (auto scalar : text->chars())
        units += utf16_width(scalar);
    return units;
}

auto utf16_prefix(ref<str> text, Index available) -> ref<str> {
    usize end {};
    for (auto scalar : text->chars()) {
        const auto width = utf16_width(scalar);
        if (width > available)
            return text->get(usize(), end).unwrap();
        available -= width;
        end += scalar.len_utf8();
    }
    return text;
}

auto limit_replacement(ref<str> text, TextRange range, ref<str> replacement, Index cap) -> ref<str> {
    if (!cap)
        return replacement;
    const auto prefix = text->get(usize(), usize(range.start)).unwrap();
    const auto suffix = text->get(usize(range.end), text->len()).unwrap();
    const auto retained = utf16_units(prefix) + utf16_units(suffix);
    return utf16_prefix(replacement, retained < cap ? cap - retained : Index {});
}

auto trim_editing_snapshot(ref<str> previous, TextRange selection, String &snapshot, Index cap) -> TextRange {
    auto value = snapshot.as_str();
    if (!cap || utf16_units(value) <= cap)
        return {};
    const auto prefix = previous->get(usize(), usize(selection.start)).unwrap();
    const auto suffix = previous->get(usize(selection.end), previous->len()).unwrap();
    auto start = usize(selection.start);
    auto old_end = usize(selection.end);
    auto new_end = value->len();
    if (prefix->len() + suffix->len() <= new_end && value->starts_with(prefix) && value->ends_with(suffix)) {
        new_end -= suffix->len();
    } else {
        const auto old_bytes = previous->as_bytes(), new_bytes = value->as_bytes();
        const auto common = min(old_bytes.len(), new_bytes.len());
        start = usize();
        while (start < common && old_bytes[start] == new_bytes[start])
            ++start;
        while (!value->is_char_boundary(start))
            --start;
        old_end = old_bytes.len();
        while (old_end > start && new_end > start && old_bytes[old_end - usize(1)] == new_bytes[new_end - usize(1)]) {
            --old_end;
            --new_end;
        }
        while (!value->is_char_boundary(new_end)) {
            ++old_end;
            ++new_end;
        }
    }
    const auto replacement = value->get(start, new_end).unwrap();
    const auto inserted = limit_replacement(previous, { Index(start.to_primitive()), Index(old_end.to_primitive()) }, replacement, cap);
    const auto kept_end = start + inserted->len();
    snapshot.replace_range(kept_end, new_end, ""_str);
    return { Index(kept_end.to_primitive()), Index(new_end.to_primitive()) };
}

auto after_removal(Index index, TextRange removed) -> Index {
    return index > removed.start ? index - (min(index, removed.end) - removed.start) : index;
}

auto normalized(ref<str> text, TextEditOptions options) -> Result<String, TextEditError> {
    if (text->len() > usize(options.max_bytes))
        return Err(edit_error(TextError::Limit));
    if (rstd::str_::from_utf8(text->as_bytes()).is_err())
        return Err(edit_error(TextError::InvalidUtf8));
    String result;
    bool cr {};
    auto chars = text->chars();
    for (auto item = chars.next(); item.is_some(); item = chars.next()) {
        auto cp = item->to_primitive();
        if (cp == 0 || (cp < 32 && cp != '\r' && cp != '\n' && cp != '\t') || cp == 127)
            return Err(edit_error(TextError::InvalidValue));
        if (options.single_line) {
            if (cp == '\n' && cr) {
                cr = false;
                continue;
            }
            cr = cp == '\r';
            if (cp == '\r' || cp == '\n' || cp == '\t' || cp == 0x85 || cp == 0x2028 || cp == 0x2029)
                cp = ' ';
        }
        result.push(char32_t(cp));
    }
    return Ok(rstd::move(result));
}
auto analyze(ref<str> text, TextEditOptions options, bool limit = true) -> Result<TextBoundaries, TextEditError> {
    if (text->len() > usize(options.max_bytes))
        return Err(edit_error(TextError::Limit));
    auto result = TextBoundaries::create(text, memory_allocator(MemoryKind::Text));
    if (result.is_err())
        return Err(edit_error(result.unwrap_err()));
    if (limit && options.max_graphemes && result->graphemes().len() - usize(1) > usize(options.max_graphemes))
        return Err(edit_error(TextError::Limit));
    return Ok(rstd::move(result).unwrap());
}
void clear_composition(TextEditState &state) {
    state.display = state.text;
    state.composing = false;
    state.composition = {};
    state.preedit_selection = None();
    state.preedit_cursor = None();
    state.display_selection = None();
    state.caret = state.selection.cursor;
}
}
struct TextEdit::Impl {
    struct Saved {
        TextBoundaries text;
        TextSelection selection;
    };
    enum class History { None,
                         Reset,
                         Insert,
                         Undo,
                         Redo };
    TextEditOptions options;
    state::Graph graph;
    Option<state::Cell<TextEditState>> cell;
    MemoryVector<Saved> undo { memory_allocator(MemoryKind::Text) }, redo { memory_allocator(MemoryKind::Text) };
    explicit Impl(TextEditOptions options) : options(options) {}
    auto allows(ref<str> proposed) const -> bool { return !options.input_filter || options.input_filter(proposed); }
    auto current() const -> Result<TextEditState, TextEditError> {
        auto result = state::read(cell->value());
        if (result.is_err())
            return Err(edit_error(result.unwrap_err()));
        return Ok(TextEditState(result.unwrap().value()));
    }
    auto publish(TextEditState next, History history = History::None) -> Result<bool, TextEditError> {
        auto read = current();
        if (read.is_err())
            return Err(read.unwrap_err());
        auto previous = rstd::move(read).unwrap();
        if (history == History::Reset)
            next.can_undo = next.can_redo = false;
        else if (history == History::Insert) {
            next.can_undo = options.history_limit != 0;
            next.can_redo = false;
        } else if (history == History::Undo) {
            next.can_undo = undo.len() > usize(1);
            next.can_redo = true;
        } else if (history == History::Redo) {
            next.can_undo = true;
            next.can_redo = redo.len() > usize(1);
        }
        if (next == previous)
            return Ok(false);
        auto result = cell->set(rstd::move(next));
        if (result.is_err())
            return Err(edit_error(result.unwrap_err()));
        auto remember = [&](MemoryVector<Saved> &list) {
            if (!options.history_limit)
                return;
            if (list.len() == usize(options.history_limit))
                list.remove(usize());
            list.push(Saved { previous.text, previous.selection });
        };
        if (history == History::Reset) {
            undo.clear();
            redo.clear();
        }
        if (history == History::Insert) {
            remember(undo);
            redo.clear();
        }
        if (history == History::Undo) {
            remember(redo);
            undo.pop();
        }
        if (history == History::Redo) {
            remember(undo);
            redo.pop();
        }
        return Ok(true);
    }
    auto replace(TextRange range, ref<str> text) -> Result<bool, TextEditError> {
        auto clean = normalized(text, options);
        if (clean.is_err())
            return Err(clean.unwrap_err());
        auto read = current();
        if (read.is_err())
            return Err(read.unwrap_err());
        auto next = rstd::move(read).unwrap();
        String value = String::make(next.text.text());
        const auto inserted = limit_replacement(next.text.text(), range, clean->as_str(), options.max_utf16_units);
        value.replace_range(usize(range.start), usize(range.end), inserted);
        bool changed = value.as_str() != next.text.text();
        if (changed) {
            if (!allows(value.as_str())) {
                clear_composition(next);
                return publish(rstd::move(next));
            }
            auto result = analyze(value.as_str(), options);
            if (result.is_err())
                return Err(result.unwrap_err());
            next.text = rstd::move(result).unwrap();
        }
        auto cursor =
            next.text.snap(range.start + Index(inserted->len().to_primitive()), TextBoundaryBias::After).unwrap();
        next.selection = { cursor, cursor };
        clear_composition(next);
        return publish(rstd::move(next), changed ? History::Insert : History::None);
    }
};
TextEdit::TextEdit(Rc<Storage> data) : data_(rstd::move(data)) {}
TextEdit::~TextEdit() = default;
TextEdit::TextEdit(TextEdit &&) = default;
auto TextEdit::operator=(TextEdit &&) -> TextEdit & = default;
auto TextEdit::create(ref<str> text, TextEditOptions options) -> Result<TextEdit, TextEditError> {
    if (!options.max_bytes || options.max_bytes > 1048576 || options.history_limit > 4096)
        return Err(edit_error(TextError::InvalidValue));
    auto clean = normalized(text, options);
    if (clean.is_err())
        return Err(clean.unwrap_err());
    const auto committed =
        options.max_utf16_units ? utf16_prefix(clean->as_str(), options.max_utf16_units) : clean->as_str();
    auto result = analyze(committed, options);
    if (result.is_err())
        return Err(result.unwrap_err());
    auto prepared = rstd::move(result).unwrap();
    auto end = Index(prepared.text()->len().to_primitive());
    auto allocator = memory_allocator(MemoryKind::Text);
    auto data = Storage::make_in(allocator.clone(), options);
    auto initialized = state::ObservationBatch::begin(data->graph.view());
    if (initialized.is_err())
        return Err(edit_error(initialized.unwrap_err()));
    auto batch = rstd::move(initialized).unwrap();
    auto cell = batch.cell(TextEditState { prepared, prepared, { end, end }, {}, {}, end });
    if (cell.is_err())
        return Err(edit_error(cell.unwrap_err()));
    data->cell = Some(rstd::move(cell).unwrap());
    batch.publish();
    return Ok(TextEdit(rstd::rc::make_rc_in<Storage>(rstd::move(allocator), rstd::move(data))));
}
auto TextEdit::impl() -> Impl & { return *data_.get()->get(); }
auto TextEdit::impl() const -> const Impl & { return *data_.get()->as_ptr().as_raw_ptr(); }
auto TextEdit::clone() const -> TextEdit { return TextEdit(data_.clone()); }
auto TextEdit::same_instance(const TextEdit &other) const -> bool { return data_.get() == other.data_.get(); }
auto TextEdit::options() const -> TextEditOptions { return impl().options; }
auto TextEdit::value() const -> state::Value<TextEditState> { return impl().cell->value(); }
auto TextEdit::state() const -> Result<TextEditState, TextEditError> { return impl().current(); }
auto TextDisplayProjection::layout_index(Index source, TextBoundaryBias bias) const -> Index {
    Index offset {};
    for (const auto &insertion : insertions_) {
        if (source < insertion.source || (source == insertion.source && bias == TextBoundaryBias::Before))
            break;
        offset = insertion.end - insertion.source;
    }
    return source + offset;
}

auto TextDisplayProjection::source_index(Index projected) const -> Index {
    Index offset {};
    for (const auto &insertion : insertions_) {
        if (projected < insertion.begin)
            break;
        if (projected <= insertion.end)
            return insertion.source;
        offset = insertion.end - insertion.source;
    }
    return projected - offset;
}

auto TextEdit::display_projection(const TextBoundaries &source) const -> Result<TextDisplayProjection, TextError> {
    TextDisplayProjection projection;
    projection.text_ = source;
    const auto transform = impl().options.output_transform;
    const auto raw = source.text();
    if (!transform || raw->is_empty())
        return Ok(rstd::move(projection));
    auto insertions = transform(source);
    if (insertions.is_empty())
        return Ok(rstd::move(projection));

    String result;
    const auto limit = usize(impl().options.max_bytes);
    if (raw->len() > limit)
        return Err(TextError::Limit);
    const auto remaining = limit - raw->len();
    usize inserted {}, previous {};
    for (const auto &insertion : insertions) {
        const auto at = usize(insertion.at);
        const auto size = insertion.text.len();
        if (at < previous || !source.contains(insertion.at))
            return Err(TextError::InvalidIndex);
        if (size > remaining - inserted)
            return Err(TextError::Limit);
        if (insertion.text.is_empty())
            continue;
        result.push_str(raw->get(previous, at).unwrap());
        const auto begin = Index(result.len().to_primitive());
        result.push_str(insertion.text.as_str());
        projection.insertions_.push({ insertion.at, begin, Index(result.len().to_primitive()) });
        inserted += size;
        previous = at;
    }
    result.push_str(raw->get(previous, raw->len()).unwrap());
    auto clean = normalized(result.as_str(), impl().options);
    if (clean.is_err() || clean->as_str() != result.as_str())
        return Err(TextError::InvalidValue);
    auto boundaries = TextBoundaries::create(result.as_str(), memory_allocator(MemoryKind::Text));
    if (boundaries.is_err())
        return Err(boundaries.unwrap_err());
    for (const auto &insertion : projection.insertions_)
        if (!boundaries->contains(insertion.begin) || !boundaries->contains(insertion.end))
            return Err(TextError::InvalidValue);
    projection.text_ = rstd::move(boundaries).unwrap();
    return Ok(rstd::move(projection));
}

auto TextEdit::set_text(ref<str> text) -> Result<bool, TextEditError> {
    auto clean = normalized(text, impl().options);
    if (clean.is_err())
        return Err(clean.unwrap_err());
    auto read = state();
    if (read.is_err())
        return Err(read.unwrap_err());
    auto next = rstd::move(read).unwrap();
    const auto cap = impl().options.max_utf16_units;
    const auto committed = cap ? utf16_prefix(clean->as_str(), cap) : clean->as_str();
    if (committed == next.text.text())
        return Ok(false);
    auto result = analyze(committed, impl().options);
    if (result.is_err())
        return Err(result.unwrap_err());
    next.text = rstd::move(result).unwrap();
    auto end = Index(next.text.text()->len().to_primitive());
    next.selection = { end, end };
    clear_composition(next);
    return impl().publish(rstd::move(next), Impl::History::Reset);
}
auto TextEdit::select(TextSelection selection) -> Result<bool, TextEditError> {
    auto read = state();
    if (read.is_err())
        return Err(read.unwrap_err());
    auto next = rstd::move(read).unwrap();
    if (!next.text.contains(selection.anchor) || !next.text.contains(selection.cursor))
        return Err(edit_error(TextError::InvalidIndex));
    next.selection = selection;
    clear_composition(next);
    return impl().publish(rstd::move(next));
}
auto TextEdit::select_all() -> Result<bool, TextEditError> {
    auto read = state();
    if (read.is_err())
        return Err(read.unwrap_err());
    return select({ 0, Index(read->text.text()->len().to_primitive()) });
}
auto TextEdit::move(TextEditMove direction, bool extend) -> Result<bool, TextEditError> {
    if (unsigned(direction) > unsigned(TextEditMove::End))
        return Err(edit_error(TextError::InvalidValue));
    auto read = state();
    if (read.is_err())
        return Err(read.unwrap_err());
    auto next = rstd::move(read).unwrap();
    auto cursor = next.selection.cursor;
    auto range = next.selection.range();
    if (!extend && range.start != range.end && (direction == TextEditMove::Previous || direction == TextEditMove::Next))
        cursor = direction == TextEditMove::Previous ? range.start : range.end;
    else if (direction == TextEditMove::Previous)
        cursor = next.text.previous(cursor).unwrap();
    else if (direction == TextEditMove::Next)
        cursor = next.text.next(cursor).unwrap();
    else if (direction == TextEditMove::Start)
        cursor = 0;
    else if (direction == TextEditMove::End)
        cursor = Index(next.text.text()->len().to_primitive());
    else if (direction == TextEditMove::PreviousWord) {
        cursor = 0;
        for (const auto &word : next.text.words())
            if (word.word && word.range.start < next.selection.cursor)
                cursor = word.range.start;
    } else {
        cursor = Index(next.text.text()->len().to_primitive());
        for (const auto &word : next.text.words())
            if (word.word && word.range.end > next.selection.cursor) {
                cursor = word.range.end;
                break;
            }
    }
    cursor =
        next.text
            .snap(cursor, direction == TextEditMove::PreviousWord ? TextBoundaryBias::Before : TextBoundaryBias::After)
            .unwrap();
    next.selection = { extend ? next.selection.anchor : cursor, cursor };
    clear_composition(next);
    return impl().publish(rstd::move(next));
}
auto TextEdit::insert(ref<str> text) -> Result<bool, TextEditError> {
    auto read = state();
    if (read.is_err())
        return Err(read.unwrap_err());
    return impl().replace(read->selection.range(), text);
}
auto TextEdit::erase_backwards() -> Result<bool, TextEditError> {
    auto read = state();
    if (read.is_err())
        return Err(read.unwrap_err());
    auto next = rstd::move(read).unwrap();
    if (next.composing)
        return cancel_composition();
    auto range = next.selection.range();
    if (range.start == range.end)
        range.start = next.text.previous(range.start).unwrap();
    return impl().replace(range, ""_str);
}
auto TextEdit::erase_forwards() -> Result<bool, TextEditError> {
    auto read = state();
    if (read.is_err())
        return Err(read.unwrap_err());
    auto next = rstd::move(read).unwrap();
    if (next.composing)
        return cancel_composition();
    auto range = next.selection.range();
    if (range.start == range.end)
        range.end = next.text.next(range.end).unwrap();
    return impl().replace(range, ""_str);
}
auto TextEdit::preedit(const TextInput &input) -> Result<bool, TextEditError> {
    if (!input.present())
        return Err(edit_error(TextError::InvalidValue));
    TextInputTransaction transaction;
    transaction.preedit = TextInput::create(input.text()).unwrap();
    if (input.selection().is_some()) {
        auto selection = *input.selection();
        transaction.preedit_cursor = Some(TextPreeditCursor { selection.end.is_some() ? *selection.end : selection.start,
                                                              selection.start,
                                                              true,
                                                              selection.end.is_some() });
    }
    return apply_input_transaction(transaction);
}
auto TextEdit::apply_input_transaction(const TextInputTransaction &transaction) -> Result<bool, TextEditError> {
    if (!transaction.valid())
        return Err(edit_error(TextError::InvalidValue));
    auto read = state();
    if (read.is_err())
        return Err(read.unwrap_err());
    auto next = rstd::move(read).unwrap();
    if (transaction.expected_surrounding.is_some() &&
        (transaction.expected_surrounding->text != next.text.identity() ||
         transaction.expected_surrounding->anchor != next.selection.anchor ||
         transaction.expected_surrounding->cursor != next.selection.cursor))
        return Err(edit_error(TextError::InvalidValue));
    if (transaction.editing.present()) {
        const auto &editing = transaction.editing;
        const auto options = impl().options;
        auto clean = normalized(editing.text.text(), options);
        if (clean.is_err())
            return Err(clean.unwrap_err());
        if (clean->as_str() != editing.text.text())
            return Err(edit_error(TextError::InvalidValue));
        const auto previous = next.text.text();
        const auto selection = next.selection.range();
        if (editing.composition.is_none()) {
            const auto removed = trim_editing_snapshot(previous, selection, *clean, options.max_utf16_units);
            const bool changed = clean->as_str() != previous;
            if (changed) {
                if (!impl().allows(clean->as_str()))
                    return cancel_composition();
                auto text = analyze(clean->as_str(), options);
                if (text.is_err())
                    return Err(text.unwrap_err());
                next.text = rstd::move(text).unwrap();
            }
            next.selection = { after_removal(editing.anchor, removed), after_removal(editing.cursor, removed) };
            clear_composition(next);
            next.caret = next.display.snap(next.selection.cursor, TextBoundaryBias::After).unwrap();
            return impl().publish(rstd::move(next), changed ? Impl::History::Insert : Impl::History::None);
        }
        const auto region = *editing.composition;
        const auto end = *region.end;
        const auto prefix = clean->as_str()->get(usize(), usize(region.start)).unwrap();
        const auto suffix = clean->as_str()->get(usize(end), clean->len()).unwrap();
        ref<str> replacement = ""_str;
        if (next.composing) {
            replacement = previous->get(usize(selection.start), usize(selection.end)).unwrap();
        } else if (previous->len() >= prefix->len() + suffix->len() && previous->starts_with(prefix) &&
                   previous->ends_with(suffix)) {
            replacement = previous->get(prefix->len(), previous->len() - suffix->len()).unwrap();
        }
        String committed = String::make(prefix);
        committed.push_str(replacement);
        committed.push_str(suffix);
        const auto replaced_end = region.start + Index(replacement->len().to_primitive());
        const auto removed = trim_editing_snapshot(previous, selection, committed, options.max_utf16_units);
        const auto start = after_removal(region.start, removed);
        const auto finish = after_removal(replaced_end, removed);
        const auto composition_end = start + end - region.start;
        auto display_index = [&](Index index) {
            if (index < region.start)
                return after_removal(index, removed);
            if (index <= end)
                return start + (index - region.start);
            return composition_end + (after_removal(replaced_end + (index - end), removed) - finish);
        };
        const bool changed = committed.as_str() != previous;
        if (changed) {
            if (!impl().allows(committed.as_str()))
                return Ok(false);
            auto value = analyze(committed.as_str(), options);
            if (value.is_err())
                return Err(value.unwrap_err());
            next.text = rstd::move(value).unwrap();
        }
        if (removed.start != removed.end) {
            const auto preedit = clean->as_str()->get(usize(region.start), usize(end)).unwrap();
            committed.replace_range(usize(start), usize(finish), preedit);
        } else {
            committed = rstd::move(clean).unwrap();
        }
        if (committed.as_str() != next.display.text()) {
            auto display = analyze(committed.as_str(), options, false);
            if (display.is_err())
                return Err(display.unwrap_err());
            next.display = rstd::move(display).unwrap();
        }
        next.selection = { start, finish };
        next.composing = true;
        next.composition = { start, composition_end };
        next.preedit_cursor = None();
        next.preedit_selection = None();
        next.display_selection = Some(TextSelection { display_index(editing.anchor), display_index(editing.cursor) });
        next.caret = next.display.snap(next.display_selection->cursor, TextBoundaryBias::After).unwrap();
        return impl().publish(rstd::move(next), changed ? Impl::History::Insert : Impl::History::None);
    }
    if (!transaction.commit.present() && !transaction.delete_before && !transaction.delete_after &&
        transaction.preedit.present() && next.composing && next.display_selection.is_none() &&
        next.preedit_cursor == transaction.preedit_cursor &&
        next.display.text()->get(usize(next.composition.start), usize(next.composition.end)).unwrap() ==
            transaction.preedit.text())
        return Ok(false);
    auto range = next.selection.range();
    auto text = next.text.text();
    auto length = Index(text->len().to_primitive());
    if (transaction.delete_before > range.start || transaction.delete_after > length - range.end ||
        !text->is_char_boundary(usize(range.start - transaction.delete_before)) ||
        !text->is_char_boundary(usize(range.end + transaction.delete_after)))
        return Err(edit_error(TextError::InvalidIndex));

    String value = String::make(text);
    value.replace_range(usize(range.end), usize(range.end + transaction.delete_after), ""_str);
    value.replace_range(usize(range.start - transaction.delete_before), usize(range.start), ""_str);
    next.selection.anchor -= transaction.delete_before;
    next.selection.cursor -= transaction.delete_before;
    range = next.selection.range();
    if (transaction.commit.present()) {
        auto clean = normalized(transaction.commit.text(), impl().options);
        if (clean.is_err())
            return Err(clean.unwrap_err());
        const auto inserted = limit_replacement(value.as_str(), range, clean->as_str(), impl().options.max_utf16_units);
        value.replace_range(usize(range.start), usize(range.end), inserted);
        auto index = range.start + Index(inserted->len().to_primitive());
        next.selection = { index, index };
    }
    bool changed = value.as_str() != text;
    if (changed) {
        if (!impl().allows(value.as_str()))
            return cancel_composition();
        auto analyzed = analyze(value.as_str(), impl().options);
        if (analyzed.is_err())
            return Err(analyzed.unwrap_err());
        next.text = rstd::move(analyzed).unwrap();
        next.selection.anchor = next.text.snap(next.selection.anchor, TextBoundaryBias::After).unwrap();
        next.selection.cursor = next.text.snap(next.selection.cursor, TextBoundaryBias::After).unwrap();
    }
    if (transaction.commit.present() || transaction.delete_before || transaction.delete_after ||
        transaction.preedit.present())
        clear_composition(next);
    if (transaction.preedit.present() && !transaction.preedit.text()->is_empty()) {
        auto clean = normalized(transaction.preedit.text(), impl().options);
        if (clean.is_err())
            return Err(clean.unwrap_err());
        if (clean->as_str() != transaction.preedit.text())
            return Err(edit_error(TextError::InvalidValue));
        auto selected = next.selection.range();
        String display = String::make(next.text.text());
        display.replace_range(usize(selected.start), usize(selected.end), transaction.preedit.text());
        auto analyzed = analyze(display.as_str(), impl().options, false);
        if (analyzed.is_err())
            return Err(analyzed.unwrap_err());
        next.display = rstd::move(analyzed).unwrap();
        next.composing = true;
        next.composition = { selected.start, selected.start + Index(transaction.preedit.text()->len().to_primitive()) };
        next.preedit_cursor = transaction.preedit_cursor;
        if (transaction.preedit_cursor.is_some() && transaction.preedit_cursor->visible) {
            auto cursor = *transaction.preedit_cursor;
            auto start = rstd::cmp::min(cursor.anchor, cursor.cursor);
            auto end = rstd::cmp::max(cursor.anchor, cursor.cursor);
            next.preedit_selection =
                Some(TextInputSelection { start, start == end && !cursor.has_range ? None<Index>() : Some(Index(end)) });
            next.caret = next.display.snap(selected.start + cursor.cursor, TextBoundaryBias::After).unwrap();
        } else
            next.caret = next.composition.end;
    }
    return impl().publish(rstd::move(next), changed ? Impl::History::Insert : Impl::History::None);
}
auto TextEdit::cancel_composition() -> Result<bool, TextEditError> {
    auto read = state();
    if (read.is_err())
        return Err(read.unwrap_err());
    auto next = rstd::move(read).unwrap();
    clear_composition(next);
    return impl().publish(rstd::move(next));
}
auto TextEdit::undo() -> Result<bool, TextEditError> {
    auto read = state();
    if (read.is_err())
        return Err(read.unwrap_err());
    auto next = rstd::move(read).unwrap();
    if (next.composing)
        return cancel_composition();
    if (impl().undo.is_empty())
        return Ok(false);
    const auto &saved = impl().undo[impl().undo.len() - usize(1)];
    next.text = saved.text;
    next.selection = saved.selection;
    clear_composition(next);
    return impl().publish(rstd::move(next), Impl::History::Undo);
}
auto TextEdit::redo() -> Result<bool, TextEditError> {
    auto read = state();
    if (read.is_err())
        return Err(read.unwrap_err());
    auto next = rstd::move(read).unwrap();
    if (next.composing)
        return cancel_composition();
    if (impl().redo.is_empty())
        return Ok(false);
    const auto &saved = impl().redo[impl().redo.len() - usize(1)];
    next.text = saved.text;
    next.selection = saved.selection;
    clear_composition(next);
    return impl().publish(rstd::move(next), Impl::History::Redo);
}
} // namespace vui
