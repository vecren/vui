export module vui:text.edit;
import :text.types;
import :state.graph;
import :input.protocol;
import :memory;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui {
struct TextSelection {
    Index anchor {}, cursor {};
    auto range() const -> TextRange { return { rstd::cmp::min(anchor, cursor), rstd::cmp::max(anchor, cursor) }; }
    auto operator==(const TextSelection &) const -> bool = default;
};
struct TextOutputInsertion {
    Index at {};
    String text;
};

using TextInputFilter = bool (*)(ref<str> proposed);
using TextOutputTransform = Vec<TextOutputInsertion> (*)(const TextBoundaries &source);

class TextDisplayProjection {
    struct Insertion {
        Index source {}, begin {}, end {};
    };
    TextBoundaries text_;
    MemoryVector<Insertion> insertions_ { memory_allocator(MemoryKind::Text) };
    friend class TextEdit;

  public:
    auto text() const -> const TextBoundaries & { return text_; }
    auto layout_index(Index source, TextBoundaryBias bias = TextBoundaryBias::After) const -> Index;
    auto source_index(Index projected) const -> Index;
};

struct TextEditOptions {
    bool single_line { true };
    Index max_graphemes {}, max_bytes { 1048576 }, history_limit { 64 };
    // When nonzero, truncate excess committed input at a Unicode scalar boundary.
    Index max_utf16_units {};
    // Reject a proposed committed edit atomically. Programmatic set_text and undo/redo bypass the filter.
    TextInputFilter input_filter {};
    // Return display-only insertions in source grapheme order, with UTF-8 byte indices.
    TextOutputTransform output_transform {};
};
struct TextEditError {
    Option<TextError> text;
    Option<state::StateError> state;
};
enum class TextEditMove { Previous,
                          Next,
                          PreviousWord,
                          NextWord,
                          Start,
                          End };
struct TextEditState {
    TextBoundaries text, display;
    TextSelection selection;
    TextRange composition;
    Option<TextInputSelection> preedit_selection;
    Index caret {};
    bool composing {}, can_undo {}, can_redo {};
    Option<TextPreeditCursor> preedit_cursor;
    Option<TextSelection> display_selection;
    auto operator==(const TextEditState &) const -> bool = default;
    auto selected_text() const -> ref<str> {
        auto range = selection.range();
        return text.text()->get(usize(range.start), usize(range.end)).unwrap();
    }
    auto committed_index(Index index, TextBoundaryBias bias = TextBoundaryBias::After) const
        -> Result<Index, TextError> {
        if (!display.contains(index))
            return Err(TextError::InvalidIndex);
        if (composing) {
            auto range = selection.range();
            if (index >= composition.end)
                index = range.end + index - composition.end;
            else if (index > composition.start)
                index = bias == TextBoundaryBias::Before ? range.start : range.end;
        }
        return text.snap(index, bias);
    }
};
class TextEdit {
    struct Impl;
    using Storage = Box<Impl, rstd::alloc::SharedAllocator>;
    Rc<Storage> data_;
    explicit TextEdit(Rc<Storage>);
    auto impl() -> Impl &;
    auto impl() const -> const Impl &;

  public:
    ~TextEdit();
    TextEdit(const TextEdit &) = delete;
    auto operator=(const TextEdit &) -> TextEdit & = delete;
    TextEdit(TextEdit &&);
    auto operator=(TextEdit &&) -> TextEdit &;
    static auto create(ref<str> text, TextEditOptions options = {}) -> Result<TextEdit, TextEditError>;
    auto clone() const -> TextEdit;
    auto same_instance(const TextEdit &other) const -> bool;
    auto options() const -> TextEditOptions;
    auto value() const -> state::Value<TextEditState>;
    auto state() const -> Result<TextEditState, TextEditError>;
    auto display_projection(const TextBoundaries &source) const -> Result<TextDisplayProjection, TextError>;
    auto set_text(ref<str>) -> Result<bool, TextEditError>;
    auto select(TextSelection) -> Result<bool, TextEditError>;
    auto select_all() -> Result<bool, TextEditError>;
    auto move(TextEditMove, bool extend = false) -> Result<bool, TextEditError>;
    auto insert(ref<str>) -> Result<bool, TextEditError>;
    auto erase_backwards() -> Result<bool, TextEditError>;
    auto erase_forwards() -> Result<bool, TextEditError>;
    auto preedit(const TextInput &) -> Result<bool, TextEditError>;
    auto apply_input_transaction(const TextInputTransaction &) -> Result<bool, TextEditError>;
    auto cancel_composition() -> Result<bool, TextEditError>;
    auto undo() -> Result<bool, TextEditError>;
    auto redo() -> Result<bool, TextEditError>;
};
} // namespace vui

export template <>
struct rstd::Impl<rstd::clone::Clone, vui::TextEdit> : rstd::DefaultInImpl<rstd::clone::Clone, vui::TextEdit> {
    auto clone() const -> vui::TextEdit { return this->self().clone(); }
};
