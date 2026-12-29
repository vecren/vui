export module vui.compose:selection;
import :callables;
import :element;
import :types;
import vui;
import rstd;
using namespace rstd::prelude;

export namespace vui {
struct SelectionTarget {
    UiDocument &document;
    UiId id;
};
// Source and offset are interpreted only by the originating selectable.
struct SelectionPosition {
    Index source {}, offset {};
    auto operator==(const SelectionPosition &) const -> bool = default;
};
struct SelectionRange {
    SelectionPosition start, end;
    auto operator==(const SelectionRange &) const -> bool = default;
};
struct SelectionEndpoint {
    UiId node;
    SelectionPosition position;
    auto operator==(const SelectionEndpoint &) const -> bool = default;
};
struct SelectionState {
    SelectionEndpoint anchor, cursor;
    bool whole_region {};
};
struct SelectionMenuInfo {
    String link;
    compose::OptionalAction<void(Point, const String &)> action;
    Option<Point> anchor;
};
struct SelectionPresentation {
    Option<SelectionRange> range;
    Color highlight;
    Option<Point> start_handle, end_handle;
    void paint_handles(Canvas &canvas) const;
};
auto hard_line_range(const TextLayout &layout, Index at) -> Option<TextRange>;

// All geometry is in content coordinates. Source revisions survive reflow.
struct Selectable {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = Selectable;
        auto revision(SelectionTarget target) const -> Serial { return rstd::trait_call<0>(this, target); }
        auto extent(SelectionTarget target) const -> Option<SelectionRange> { return rstd::trait_call<1>(this, target); }
        auto valid(SelectionTarget target, SelectionPosition at) const -> bool { return rstd::trait_call<2>(this, target, at); }
        auto before(SelectionTarget target, SelectionPosition a, SelectionPosition b) const -> bool { return rstd::trait_call<3>(this, target, a, b); }
        auto hit(SelectionTarget target, Point point, bool exact) const -> Option<SelectionPosition> { return rstd::trait_call<4>(this, target, point, exact); }
        auto text(SelectionTarget target, SelectionRange range) const -> String { return rstd::trait_call<5>(this, target, range); }
        auto caret(SelectionTarget target, SelectionPosition at) const -> Option<Rect> { return rstd::trait_call<6>(this, target, at); }
        auto expand(SelectionTarget target, SelectionPosition at, bool word) const -> Option<SelectionRange> { return rstd::trait_call<7>(this, target, at, word); }
        auto menu(SelectionTarget target, Point point, bool keyboard, Option<Serial> focused) const -> SelectionMenuInfo { return rstd::trait_call<8>(this, target, point, keyboard, focused); }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::revision, &T::extent, &T::valid, &T::before, &T::hit, &T::text, &T::caret, &T::expand, &T::menu>;
};
namespace selection_detail {
struct ReadSelection;
using Registration = rstd::rc::Weak<ReadSelection>;
struct SelectionRegistrar {
    rstd::collections::HashMap<UiId, Registration> nodes;
    struct Placed;
    auto ordered(const ReadSelection &owner) const -> Vec<Placed>;
    auto lookup(UiId id) const -> Option<rstd::rc::Rc<ReadSelection>>;
    void remove(const ReadSelection &node);
};
}

class SelectionRegion {};

// A group coordinates independent regions in one window.
class SelectionGroup {
    friend class SelectionContainer;
    friend struct selection_detail::ReadSelection;
    auto owns(const SelectionRegion &region) const -> bool;
    selection_detail::SelectionRegistrar registrar_;
    selection_detail::Registration current_;
    Vec<selection_detail::Registration> parts_;
    SelectionState selection_ {};
    Option<String> whole_;
    bool handles_ {};

  public:
    void clear();
    auto select_paragraph() -> bool;
    auto selected() const -> bool;
    auto state() const -> Option<SelectionState>;
    auto selected_text() const -> Option<String>;
    auto retain_for_menu(const SelectionRegion &region) -> Option<String>;
    auto presentation(UiId node) const -> SelectionPresentation;
};

struct ReadSelectionOptions {
    rstd::rc::Rc<SelectionGroup> group;
    Color highlight { 0.035f, 0.12f, 0.32f, 0.35f };
    compose::OptionalAction<void(Point, const String &, const String &)> on_context;
    compose::OptionalAction<void(bool)> on_copy;
    // Without a region the pointer must hit selected text.
    rstd::rc::Rc<SelectionRegion> region;
    // The document owns reading order and any blocks outside the mounted viewport.
    compose::OptionalAction<String()> region_text;
};

class SelectionContainer {
    ReadSelectionOptions options_;

  public:
    explicit SelectionContainer(ReadSelectionOptions options = {});
    auto options() const -> ReadSelectionOptions { return options_; }
    auto state() const -> Option<SelectionState>;
    auto selected_text() const -> Option<String>;
    void clear();
};
}
export namespace vui::compose {
// Custom content draws the group's presentation around its own glyphs.
auto with_selection(Element element, ReadSelectionOptions options, rstd::rc::Rc<dyn<Selectable>> provider) -> Element;
auto selectable_text(UiTextValue value, const ReadSelectionOptions &options, source_location source = source_location::current()) -> Element;
}
