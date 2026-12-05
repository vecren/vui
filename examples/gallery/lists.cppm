export module vui.examples.gallery:lists;
import :choices;
import :style;
import :glass;
import vui.compose;
import rstd;

namespace examples::gallery::detail {
using rstd::rc::Rc;

enum class LevelMode { List, Grid };

struct Level {
    Serial id;
    bool bonus;
    friend auto operator==(const Level &, const Level &) -> bool = default;
};

struct LevelRows {
    static constexpr Index count = 2048;

    static auto initial_levels() -> Vec<Level> {
        auto levels = Vec<Level>::with_capacity(usize(count));
        for (Serial id = 1; id <= count; ++id)
            levels.push({id, id % 8 == 1});
        return levels;
    }

    state::Cell<Vec<Level>> levels;
    state::Cell<Serial> selected;
    state::Cell<LevelMode> mode;
    TextEdit search{TextEdit::create(""_str, {.max_bytes = 64}).unwrap()};
    cx::SaveableScope details{count};
    cx::LazyState list, grid;

    explicit LevelRows(state::Graph &graph)
        : levels(graph
                     .cell(initial_levels(),
                           [](const Vec<Level> &left, const Vec<Level> &right) {
                               if (left.len() != right.len())
                                   return false;
                               for (usize i{}; i < left.len(); ++i)
                                   if (left[i] != right[i])
                                       return false;
                               return true;
                           })
                     .unwrap()),
          selected(graph.cell(Serial(1)).unwrap()), mode(graph.cell(LevelMode::List).unwrap()) {}
};

namespace {
constexpr Index levels_per_section = 128;
constexpr Index jump_count = 64;
constexpr Scalar section_header_height = 34;
constexpr Scalar segment_width = 64, segment_height = 34, segment_inset = 3;
constexpr Scalar scrollbar_width = 8, scrollbar_thumb_width = 4;

auto level_title(Serial id) -> String { return rstd::format("Level {:04}", id); }

auto matches_level(Serial id, ref<str> filter) -> bool {
    if (filter.is_empty())
        return true;
    auto title = level_title(id);
    title.as_mut_str().make_ascii_lowercase();
    return title.as_str().contains(filter);
}

void move_level(cx::Borrowed<LevelRows> rows, Serial selected, Option<Serial> neighbor, bool down) {
    if (!neighbor)
        return;
    const auto levels = state::read(rows->levels.value()).unwrap();
    const auto data = levels.value().as_slice();
    auto source = data.len();
    auto destination = data.len();
    for (usize i{}; i < data.len(); ++i) {
        if (data[i].id == selected)
            source = i;
        if (data[i].id == *neighbor)
            destination = i;
    }
    if (source == data.len() || destination == data.len() || (source < destination) != down ||
        source / usize(levels_per_section) != destination / usize(levels_per_section))
        return;
    auto order = Vec<Level>::from(data);
    rstd::swap(order[source], order[destination]);
    rows->levels.set(rstd::move(order)).unwrap();
}

auto detail_button(cx::State<bool> expanded, bool open, Serial id) -> cx::Element {
    const auto glyph = open ? "⌄"_str : "›"_str;
    auto appearance = ButtonStyleBuilder{button_style()}.normal(white(0)).focused(white(0)).build();
    auto button = finished_button(
                      button_label(glyph, muted),
                      [expanded] { expanded.update([](bool visible) { return !visible; }).unwrap(); }, appearance, false)
                      .style(NodeStyleBuilder{}.width(36).height(36).vertical(Alignment::Center).build());
    auto semantics = Button::default_semantics();
    semantics.label = rstd::format("{} Level {:04} details", open ? "Collapse"_str : "Expand"_str, id);
    return cx::with_semantics(rstd::move(button), rstd::move(semantics));
}

auto level_item(cx::Borrowed<LevelRows> rows, Level level, Option<Serial> previous, Option<Serial> next)
    -> cx::Element {
    return cx::saveable_state_scope(
        rows->details, cx::Key{level.id},
        cx::Content{[rows, level, previous, next](cx::CompositionContext &context) -> cx::Element {
            const auto selected = cx::require(context.read(rows->selected.value())).value();
            auto expanded = cx::require(context.saved_state(cx::Key{"expanded"_str}, bool(level.bonus)));
            const auto open = cx::require(context.read(expanded.value())).value();
            const auto active = selected == level.id;
            auto name = level_title(level.id);
            auto title = label(name.as_str(), 14, foreground, true);
            if (open)
                title = cx::Column{rstd::move(title),
                                   label(level.bonus ? "Bonus stage"_str : "Standard stage"_str, 12, muted)}
                            .style(NodeStyleBuilder{}.vertical(Alignment::Center).hit_test_visible(false).build())
                            .gap(2);
            auto check = label(active ? "✓"_str : ""_str, 15, foreground, true).style(label_style().width(15).build());
            auto heading = cx::Row{rstd::move(check), rstd::move(title)}.gap(5).style(
                NodeStyleBuilder{}.vertical(Alignment::Center).hit_test_visible(false).build());
            auto select = finished_button(
                              rstd::move(heading), [rows, id = level.id] { rows->selected.set(id).unwrap(); },
                              ButtonStyleBuilder{button_style()}.normal(white(0)).focused(white(0)).build(), false)
                              .style(NodeStyleBuilder{}.horizontal(Alignment::Stretch).min_height(42).padding(6).build())
                              .weight(1);
            auto semantics = Button::default_semantics();
            semantics.label = rstd::move(name);
            semantics.selected = Some(bool(active));
            auto actions = Vec<ChoiceItem>();
            actions.push({"Move up"_str, cx::Action<void()>{[rows, id = level.id, previous] {
                              move_level(rows, id, previous, false);
                          }},
                          previous.is_some()});
            actions.push({"Move down"_str,
                          cx::Action<void()>{[rows, id = level.id, next] { move_level(rows, id, next, true); }},
                          next.is_some()});
            return cx::Row{cx::with_semantics(rstd::move(select), rstd::move(semantics)),
                           detail_button(expanded, open, level.id),
                           action_menu(cx::Key{level.id}, "Level actions"_str, rstd::move(actions))}
                .gap(3)
                .style(NodeStyleBuilder{}
                           .horizontal(Alignment::Stretch)
                           .min_height(44)
                           .padding(3)
                           .background(active ? selected_surface : white(.014f))
                           .radius(8)
                           .hit_self(false)
                           .build());
        }});
}

struct LevelMatch {
    Index model, layout;
};

struct LevelContent {
    cx::LazyContent lazy;
    Rc<Vec<LevelMatch>> matches{rstd::rc::make_rc<Vec<LevelMatch>>()};
};

auto level_content(cx::Borrowed<LevelRows> rows, state::ValueSnapshot<Vec<Level>> levels, ref<str> filter)
    -> LevelContent {
    LevelContent content;
    const auto data = levels.value().as_slice();
    const auto count = Index(data.len().to_primitive());
    for (Index section{}; section < count; section += levels_per_section) {
        const auto end = rstd::min(section + levels_per_section, count);
        const auto first_match = content.matches->len();
        const auto first_item = content.lazy.count() + 1;
        for (Index index = section; index < end; ++index) {
            if (matches_level(data[usize(index)].id, filter)) {
                const auto local = Index((content.matches->len() - first_match).to_primitive());
                content.matches.get()->push({index, first_item + local});
            }
        }
        const auto matches = Index((content.matches->len() - first_match).to_primitive());
        if (!matches)
            continue;

        auto title = rstd::format("Levels {:04}-{:04}", section + 1, end);
        auto key = cx::Key{title.as_str()};
        cx::require(content.lazy.sticky_header(cx::Content{[title = rstd::move(title)] {
                                                   return cx::Stack{label(title.as_str(), 13, foreground, true)}.style(
                                                       NodeStyleBuilder{}
                                                           .horizontal(Alignment::Stretch)
                                                           .height(section_header_height)
                                                           .padding(8)
                                                           .background(field_surface)
                                                           .radius(6)
                                                           .build());
                                               }},
                                               Some(rstd::move(key))));
        auto level_at = [levels, visible = content.matches, first_match](Index index) {
            return levels.value()[usize((*visible)[first_match + usize(index)].model)];
        };
        cx::require(content.lazy.items(
            matches,
            [rows, level_at, matches](Index index) {
                const auto previous = index ? Some(level_at(index - 1).id) : None<Serial>();
                const auto next = index + 1 < matches ? Some(level_at(index + 1).id) : None<Serial>();
                return level_item(rows, level_at(index), previous, next);
            },
            [level_at](Index index) {
                const auto level = level_at(index);
                return cx::LazyItemInfo{.key = Some(cx::Key{level.id}),
                                        .content_type = Some(cx::Key{Serial(level.bonus)}),
                                        .animation = Some(cx::LazyItemAnimationOptions{})};
            },
            [](Index index, cx::LazyGridSpanScope span) { return index == 0 ? span.max_line_span : Index(1); }));
    }
    return content;
}

void jump_levels(cx::LazyState &state, const cx::LazyContent &content, slice<LevelMatch> matches) {
    const auto layout = state.current_layout_info();
    if (!layout || matches.len() <= usize(jump_count))
        return;
    const auto header = content.header_before(layout->first_visible_index);
    Scalar obscured{};
    for (const auto &item : layout->visible_items())
        if (header == Some(Index(item.index)))
            obscured = rstd::cmp::max(Scalar(0), item.bounds.y + item.bounds.height);
    Option<Index> first;
    for (const auto &item : layout->visible_items()) {
        if (item.bounds.y + item.bounds.height > obscured + .1 &&
            content.header_before(item.index) != Some(Index(item.index)) && (!first || item.index < *first))
            first = Some(Index(item.index));
    }
    if (!first)
        return;
    usize current{};
    while (current < matches.len() && matches[current].layout < *first)
        ++current;
    if (current == matches.len())
        return;
    const auto destination = (current + usize(jump_count)) % matches.len();
    state.animate_scroll_to_item(matches[destination].layout, -section_header_height).unwrap();
}

auto mode_button(cx::Borrowed<LevelRows> rows, LevelMode current, LevelMode target, ref<str> title) -> cx::Element {
    const auto active = current == target;
    auto properties = Button::default_semantics();
    properties.role = SemanticsRole::RadioButton;
    properties.label = String::make(title);
    properties.checked = Some(bool(active));
    const auto appearance = ButtonStyleBuilder{}.normal(white(0)).focused(white(0)).pressed(pressed_surface).radius(6).build();
    auto button = finished_button(button_label(title, active ? foreground : muted),
                                  [rows, target] { rows->mode.set(target).unwrap(); }, appearance, false)
                      .style(NodeStyleBuilder{}.width(segment_width).height(segment_height).build());
    return cx::with_semantics(rstd::move(button), rstd::move(properties));
}

[[vui::compose]]
auto mode_switch(cx::Borrowed<LevelRows> rows, LevelMode mode) -> cx::Element {
    auto indicator = cx::node();
    cx::effect({cx::Key{Serial(mode)}},
               [indicator, mode](cx::CommittedContext &committed) -> cx::ComposeResult<cx::EffectLease> {
                   auto id = committed.resolve(indicator);
                   if (id.is_err())
                       return Err(id.unwrap_err());
                   const auto x = mode == LevelMode::Grid ? segment_width : Scalar(0);
                   auto animation = committed.session().document().animate_transform(
                       *id, {1, 0, 0, 1, x, 0}, {170'000'000, AnimationEasing::EaseInOut, AnimationEndPolicy::CommitFinal});
                   if (animation.is_err())
                       return Err(cx::ComposeError(cx::ComposeStage::Effect));
                   return Ok(cx::EffectLease{});
               });
    auto highlight = cx::native(LayoutKind::Leaf)
                         .style(NodeStyleBuilder{}.width(segment_width).height(segment_height).background(selected_surface)
                                    .radius(6).hit_test_visible(false).build())
                         .reference(indicator);
    auto buttons = cx::Row{
        mode_button(rows, mode, LevelMode::List, "List"_str),
        mode_button(rows, mode, LevelMode::Grid, "Grid"_str),
    }.hit_self(false);
    return cx::Stack { rstd::move(highlight), rstd::move(buttons) }
        .style(NodeStyleBuilder{}.height(segment_height + 2 * segment_inset).padding(segment_inset)
                   .background(panel_surface).radius(10).hit_self(false).build());
}

auto level_search(const TextEdit &model) -> cx::Element {
    TextFieldStyle appearance;
    appearance.format = text_format(14);
    appearance.text = foreground;
    appearance.placeholder = muted;
    appearance.caret = foreground;
    appearance.composition = muted;
    appearance.selection = selected_surface;
    constexpr Scalar radius = 8;
    auto field = cx::basic_text_field(model, {.appearance = appearance,
                                              .placeholder = String::make("Find a level"_str),
                                              .semantic_label = String::make("Find a level"_str),
                                              .input_action = TextInputAction::Search})
                     .style(NodeStyleBuilder{}.horizontal(Alignment::Stretch).height(40).build());
    return rstd::move(field).modifier(cx::Modifier {}
        .then(ControlFinish { .radius = Some(Scalar(radius)) })
        .background(panel_surface, radius)
        .padding(10));
}

[[vui::compose]]
auto level_view(cx::Borrowed<LevelRows> rows, String filter) -> cx::Element {
    const auto mode = cx::read(rows->mode.value()).value();
    auto levels = cx::read(rows->levels.value());
    auto content = level_content(rows, levels, filter.as_str());
    auto view_ref = cx::node(cx::Key{Serial(mode)});
    auto rail_ref = cx::node();
    auto view = view_ref;
    auto rail = rail_ref;
    cx::effect({cx::Key{Serial(mode)}},
               [view, rail](cx::CommittedContext &committed) -> cx::ComposeResult<cx::EffectLease> {
                   auto target = committed.resolve(view);
                   if (target.is_err())
                       return Err(target.unwrap_err());
                   auto scrollbar = committed.resolve(rail);
                   if (scrollbar.is_err())
                       return Err(scrollbar.unwrap_err());
                   auto result = Scrollbar::bind_scroll_view(committed.session().document(), *scrollbar, *target);
                   if (result.is_err())
                       return Err(cx::ComposeError(cx::ComposeStage::Effect, Some(result.unwrap_err())));
                   return Ok(cx::EffectLease{});
               });

    auto state = mode == LevelMode::Grid ? rows->grid : rows->list;
    const auto has_matches = !content.matches->is_empty();
    const auto can_jump = content.matches->len() > usize(jump_count);
    auto jump = finished_button(
                    button_label("Jump +64"_str, can_jump ? foreground : muted),
                    [state, lazy = content.lazy, matches = content.matches]() mutable {
                        jump_levels(state, lazy, matches->as_slice());
                    },
                    button_style(), false)
                    .style(NodeStyleBuilder{}.width(100).height(38).vertical(Alignment::Center).enabled(can_jump).build());
    auto spacer = cx::Stack{}.weight(1).hit_self(false);
    auto toolbar = cx::Row{mode_switch(rows, mode), rstd::move(spacer), rstd::move(jump)}
                       .style(NodeStyleBuilder{}.horizontal(Alignment::Stretch).hit_self(false).build())
                       .gap(4);

    const cx::LazyOptions options{.spacing = 4, .cross_spacing = 6, .estimated_extent = 48};
    auto viewport = mode == LevelMode::Grid
                        ? cx::lazy_vertical_grid(cx::GridCells::adaptive(190), rstd::move(content.lazy), options, state)
                        : cx::lazy_column(rstd::move(content.lazy), options, state);
    viewport = rstd::move(viewport).style(fill().build()).reference(view).weight(1);

    auto thumb_surface = cx::native(LayoutKind::Leaf)
                            .style(NodeStyleBuilder{}.width(scrollbar_thumb_width).horizontal(Alignment::Center)
                                       .vertical(Alignment::Stretch).background(muted).radius(scrollbar_thumb_width / 2)
                                       .hit_test_visible(false).build());
    auto thumb = cx::Stack { rstd::move(thumb_surface) }.hit_self(false);
    auto scrollbar = control_finish(
        cx::scrollbar(rstd::move(thumb),
                      {.axis = ScrollbarAxis::Vertical, .minimum_handle = 36, .focus_on_press = false})
            .style(NodeStyleBuilder{}
                       .width(scrollbar_width)
                       .vertical(Alignment::Stretch)
                       .radius(scrollbar_width / 2)
                       .visible(has_matches)
                       .build())
            .reference(rail),
        false);
    auto body = cx::Row{rstd::move(viewport), rstd::move(scrollbar)}.gap(4).style(fill().hit_self(false).build());
    auto empty = label("No matching levels"_str, 14, muted)
                     .style(label_style().horizontal(Alignment::Center).visible(!has_matches).build());
    auto list_panel = glass(LayoutKind::Stack, cx::elements({rstd::move(body), rstd::move(empty)}), {.opacity = .74f})
                          .style(fill().padding(6).radius(panel_radius).hit_self(false).build())
                          .weight(1);
    return cx::Column{rstd::move(toolbar), rstd::move(list_panel)}.style(fill().hit_self(false).build()).gap(10);
}
} // namespace

[[vui::compose]]
auto lists(cx::Borrowed<LevelRows> rows) -> cx::Element {
    auto search = cx::read(rows->search.value());
    auto filter = String::make(search.value().text.text().trim());
    filter.as_mut_str().make_ascii_lowercase();
    auto content = level_view(rows, rstd::move(filter));
    return cx::Column{level_search(rows->search), rstd::move(content).weight(1)}
        .style(fill().hit_self(false).build())
        .gap(10);
}
} // namespace examples::gallery::detail
