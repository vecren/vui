export module vui.examples.gallery:lists;
import :choices;
import :style;
import :glass;
import vui.compose;
import rstd;

namespace examples::gallery::detail {
using rstd::rc::Rc;

enum class LevelMode { List,
                       Grid };

struct Level {
    Serial id;
    bool bonus;
    friend auto operator==(const Level &, const Level &) -> bool = default;
};

struct LevelRows {
    static constexpr Index count = 2048;
    using Selection = state::KeyedStore<Serial, bool>;

    static auto initial_levels() -> Vec<Level> {
        auto levels = Vec<Level>::with_capacity(usize(count));
        for (Serial id = 1; id <= count; ++id)
            levels.push({ id, id % 8 == 1 });
        return levels;
    }

    state::Cell<Vec<Level>> levels;
    Selection selection;
    state::Cell<LevelMode> mode;
    TextEdit search { TextEdit::create(""_str, { .max_bytes = 64 }).unwrap() };
    cx::SaveableScope details { count };
    cx::LazyState list, grid;

    explicit LevelRows(state::Graph &graph)
        : levels(graph
                     .cell(initial_levels(),
                           [](const Vec<Level> &left, const Vec<Level> &right) {
                               if (left.len() != right.len())
                                   return false;
                               for (usize i {}; i < left.len(); ++i)
                                   if (left[i] != right[i])
                                       return false;
                               return true;
                           })
                     .unwrap()),
          selection(Selection::create(graph).unwrap()), mode(graph.cell(LevelMode::List).unwrap()),
          selected_id_(graph.cell(Serial {}).unwrap()) {
        select(1);
    }

    void select(Serial id) {
        auto update = state::begin_update(selection.graph()).unwrap();
        const auto previous = update.read(selected_id_).unwrap().value();
        if (previous == id)
            return;
        using Change = Selection::Change;
        const Change changes[] { Change::erase(previous), Change::set(id, true) };
        selection.stage(update, slice<Change>::from_array(changes)).unwrap();
        update.set(selected_id_, id).unwrap();
        update.commit().unwrap();
    }

  private:
    state::Cell<Serial> selected_id_;
};

namespace {
constexpr Index levels_per_section = 128;
constexpr Index jump_count = 64;
constexpr Scalar section_header_height = 34;
constexpr Scalar segment_width = 64, segment_height = 30, segment_inset = 3;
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
    for (usize i {}; i < data.len(); ++i) {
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
    auto appearance = ButtonStyleBuilder { button_style() }.normal(white(0)).focused(white(0)).build();
    auto button = finished_button(
                      button_label(glyph, muted),
                      [expanded] {
                          expanded.update([](bool visible) {
                                      return !visible;
                                  })
                              .unwrap();
                      },
                      appearance,
                      false)
                      .modifier(cx::Modifier {}.size(36, 36));
    auto semantics = Button::default_semantics();
    semantics.label = rstd::format("{} Level {:04} details", open ? "Collapse"_str : "Expand"_str, id);
    return cx::with_semantics(rstd::move(button), rstd::move(semantics));
}

auto level_item(cx::Borrowed<LevelRows> rows, Level level, Option<Serial> previous, Option<Serial> next)
    -> cx::Element {
    return cx::saveable_state_scope(
        rows->details,
        cx::Key { level.id },
        [rows, level, previous, next]() -> cx::Element {
            const auto selected = cx::read(rows->selection, level.id);
            auto expanded = cx::saved_state(cx::Key { "expanded"_str }, bool(level.bonus));
            const auto open = expanded.get();
            const auto active = selected && *selected;
            const bool tile = cx::read(rows->mode.value()) == LevelMode::Grid;
            auto name = level_title(level.id);
            auto title = label(name.as_str(), 14, active ? accent : foreground, true);
            if (open)
                title = cx::column({ .gap = 2 }, { rstd::move(title), label(level.bonus ? "Bonus stage"_str : "Standard stage"_str, 12, muted) })
                            .hit_test_visible(false);
            auto check = label(active ? "✓"_str : ""_str, 15, accent, true).style(label_style().build()).modifier(cx::Modifier {}.width(15));
            auto heading = cx::row({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = 10, .align = cx::Align::Center }, { rstd::move(check), rstd::move(title) })
                               .hit_test_visible(false);
            auto select = finished_button(
                              rstd::move(heading),
                              [rows, id = level.id] {
                                  rows->select(id);
                              },
                              ButtonStyleBuilder { button_style() }.normal(white(0)).focused(white(0)).build(),
                              false)
                              .modifier(cx::Modifier {}.height({ .min = 42 }).padding(6));
            auto semantics = Button::default_semantics();
            semantics.label = rstd::move(name);
            semantics.selected = Some(bool(active));
            auto actions = Vec<ChoiceItem>();
            actions.push({ "Move up"_str, [rows, id = level.id, previous] {
                              move_level(rows, id, previous, false);
                          },
                           previous.is_some() });
            actions.push({ "Move down"_str, [rows, id = level.id, next] {
                              move_level(rows, id, next, true);
                          },
                           next.is_some() });
            return cx::row({ .modifier = cx::Modifier {}.width(cx::Fill).height({ .min = tile ? 92. : 44. }).background(active ? selected_surface : (tile ? field_surface : white(0)), 9).padding(3), .gap = 3, .align = cx::Align::Center, .hit_self = false }, { cx::row_item({ .weight = 1 }, cx::with_semantics(rstd::move(select), rstd::move(semantics))), detail_button(expanded, open, level.id), action_menu(cx::Key { level.id }, "Level actions"_str, rstd::move(actions)) });
        });
}

struct LevelMatch {
    Index model, layout;
};

struct LevelContent {
    cx::LazyContent lazy;
    Rc<const Vec<LevelMatch>> matches;
};

auto level_content(cx::Borrowed<LevelRows> rows, state::ValueSnapshot<Vec<Level>> levels, ref<str> filter)
    -> LevelContent {
    const auto data = levels.value().as_slice();
    const auto count = Index(data.len().to_primitive());
    auto visible = rstd::rc::make_rc<Vec<LevelMatch>>();
    auto content = cx::lazy_content([&](cx::LazyListScope &list) {
        for (Index section {}; section < count; section += levels_per_section) {
            const auto end = rstd::min(section + levels_per_section, count);
            const auto first_match = visible->len();
            const auto first_item = list.count() + 1;
            for (Index index = section; index < end; ++index) {
                if (matches_level(data[usize(index)].id, filter)) {
                    const auto local = Index((visible->len() - first_match).to_primitive());
                    visible.get()->push({ index, first_item + local });
                }
            }
            const auto matches = Index((visible->len() - first_match).to_primitive());
            if (!matches)
                continue;

            auto title = rstd::format("Levels {:04}-{:04}", section + 1, end);
            auto key = cx::Key { title.as_str() };
            list.sticky_header({ .key = Some(rstd::move(key)) }, [title = rstd::move(title)] {
                return cx::row({ .modifier = cx::Modifier {}.width(cx::Fill).height(section_header_height).background(field_surface, 6).padding(Insets { 8, 0, 8, 0 }),
                                 .align = cx::Align::Center },
                               { label(title.as_str(), 13, foreground, true) });
            });
            auto level_at = [levels, items = visible.to_const(), first_match](Index index) {
                return levels.value()[usize((*items)[first_match + usize(index)].model)];
            };
            list.items(
                matches,
                {
                    .key = [level_at](Index index) {
                        return cx::Key { level_at(index).id };
                    },
                    .content_type = [level_at](Index index) {
                        return cx::Key { Serial(level_at(index).bonus) };
                    },
                    .span = [](Index index, cx::LazyGridSpanScope span) {
                        return index == 0 ? span.max_line_span : Index(1);
                    },
                    .animation = Some(cx::LazyItemAnimationOptions {}),
                },
                [rows, level_at, matches](Index index) {
                    const auto previous = index ? Some(level_at(index - 1).id) : None<Serial>();
                    const auto next = index + 1 < matches ? Some(level_at(index + 1).id) : None<Serial>();
                    return level_item(rows, level_at(index), previous, next);
                });
        }
    });
    return { rstd::move(content), visible.to_const() };
}

void jump_levels(cx::LazyState &state, const cx::LazyContent &content, slice<LevelMatch> matches) {
    const auto layout = state.current_layout_info();
    if (!layout || matches.len() <= usize(jump_count))
        return;
    const auto header = content.header_before(layout->first_visible_index);
    Scalar obscured {};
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
    usize current {};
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
    const auto appearance = ButtonStyleBuilder {}.normal(white(0)).focused(white(0)).pressed(pressed_surface).radius(6).build();
    auto button = finished_button(button_label(title, active ? foreground : muted), [rows, target] {
                      rows->mode.set(target).unwrap();
                  },
                                  appearance,
                                  false)
                      .modifier(cx::Modifier {}.size(segment_width, segment_height));
    return cx::with_semantics(rstd::move(button), rstd::move(properties));
}

[[vui::compose]]
auto mode_switch(cx::Borrowed<LevelRows> rows, LevelMode mode) -> cx::Element {
    auto indicator = cx::node();
    cx::on_change({ mode, indicator }, [indicator, mode](cx::CommittedContext &committed) -> cx::ComposeResult<empty> {
        auto id = committed.resolve(indicator);
        if (id.is_err())
            return Err(id.unwrap_err());
        const auto x = mode == LevelMode::Grid ? segment_width : Scalar(0);
        auto animation = committed.session().document().animate_transform(
            *id,
            { 1, 0, 0, 1, x, 0 },
            { 170'000'000, AnimationEasing::EaseInOut, AnimationEndPolicy::CommitFinal });
        if (animation.is_err())
            return Err(cx::ComposeError(cx::ComposeStage::Effect));
        return Ok(empty {});
    });
    auto highlight = cx::native(LayoutKind::Leaf)
                         .style(NodeStyleBuilder {}.background(selected_surface).radius(6).build())
                         .hit_test_visible(false)
                         .modifier(cx::Modifier {}.size(segment_width, segment_height))
                         .reference(indicator);
    auto buttons = cx::Row {
        mode_button(rows, mode, LevelMode::List, "List"_str),
        mode_button(rows, mode, LevelMode::Grid, "Grid"_str),
    }
                       .hit_self(false);
    return cx::Stack { rstd::move(highlight), rstd::move(buttons) }
        .style(NodeStyleBuilder {}.background(field_surface).radius(10).build())
        .hit_self(false)
        .modifier(cx::Modifier {}.height(segment_height + 2 * segment_inset).padding(segment_inset));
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
    auto field = cx::basic_text_field(model, { .appearance = appearance, .placeholder = String::make("Find a level"_str), .semantic_label = String::make("Find a level"_str), .input_action = TextInputAction::Search })
                     .modifier(cx::Modifier {}.width(cx::Fill).height(40).then(ControlFinish { .radius = Some(Scalar(radius)) }).background(field_surface, radius).padding(Insets { 40, 10, 10, 10 }));
    return cx::stack({ .modifier = cx::Modifier {}.width(cx::Fill), .align = { .y = cx::Align::Center }, .hit_self = false },
                     { rstd::move(field), cx::row({ .modifier = cx::Modifier {}.padding(Insets { 10, 0, 0, 0 }), .hit_test_visible = false }, { icon(Glyph::Search, muted) }) });
}

[[vui::compose]]
auto level_view(cx::Borrowed<LevelRows> rows, String filter, PageLayout page) -> cx::Element {
    const auto mode = cx::read(rows->mode.value());
    auto levels = cx::snapshot(rows->levels.value());
    auto content = cx::remember({ cx::by_identity(levels), filter.as_str() }, [&] {
        return level_content(rows, levels, filter.as_str());
    });
    auto view = cx::node(cx::Key { Serial(mode) });
    auto rail = cx::node();
    cx::effect({ view, rail },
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
                   return Ok(cx::EffectLease {});
               });

    auto state = mode == LevelMode::Grid ? rows->grid : rows->list;
    const auto has_matches = !content.matches->is_empty();
    const auto can_jump = content.matches->len() > usize(jump_count);
    auto jump = finished_button(
                    button_label("Skip 64 levels"_str, can_jump ? foreground : muted),
                    [state, lazy = content.lazy, matches = content.matches]() mutable {
                        jump_levels(state, lazy, matches->as_slice());
                    },
                    button_style(),
                    false)
                    .style(NodeStyleBuilder {}.enabled(can_jump).build())
                    .modifier(cx::Modifier {}.size(106, 36));
    auto actions = cx::row({ .gap = 10, .align = cx::Align::Center }, { mode_switch(rows, mode), rstd::move(jump) });
    auto search = level_search(rows->search);
    auto toolbar = page.width >= 500 ? cx::row({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = 16, .align = cx::Align::Center },
                                          { cx::row_item({ .weight = 1 }, rstd::move(search)), rstd::move(actions) })
                                : cx::column({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = 10 }, { rstd::move(search), rstd::move(actions) });
    const cx::LazyOptions options { .state = state, .content_padding = PaddingValues(page.content_padding), .spacing = mode == LevelMode::Grid ? 12. : 4., .cross_spacing = 12, .estimated_extent = mode == LevelMode::Grid ? 92. : 48. };
    auto viewport = mode == LevelMode::Grid
                        ? cx::lazy_vertical_grid(cx::GridCells::adaptive(226), options, rstd::move(content.lazy))
                        : cx::lazy_column(options, rstd::move(content.lazy));
    viewport = rstd::move(viewport).modifier(fill_size()).reference(view);

    auto thumb_surface = cx::native(LayoutKind::Leaf)
                             .style(NodeStyleBuilder {}.background(muted).radius(scrollbar_thumb_width / 2).build())
                             .hit_test_visible(false)
                             .modifier(cx::Modifier {}.width(scrollbar_thumb_width).height(cx::Fill));
    auto thumb = cx::stack({ .align = { .x = cx::Align::Center } }, { rstd::move(thumb_surface) }).hit_self(false);
    auto scrollbar = control_finish(
        cx::scrollbar(rstd::move(thumb),
                      { .axis = ScrollbarAxis::Vertical, .minimum_handle = 36, .focus_on_press = false })
            .style(NodeStyleBuilder {}.radius(scrollbar_width / 2).visible(has_matches).build())
            .modifier(cx::Modifier {}.width(scrollbar_width).height(cx::Fill))
            .reference(rail),
        false);
    auto body = cx::row({ .gap = 4 }, { cx::row_item({ .weight = 1 }, rstd::move(viewport)), rstd::move(scrollbar) }).hit_self(false).modifier(fill_size().padding(Insets { 16, 16, 16, 0 }));
    auto empty = label("No matching levels"_str, 14, muted)
                     .style(label_style().visible(!has_matches).build());
    auto overlay = cx::stack({ .modifier = fill_size(), .align = { .x = cx::Align::Center, .y = cx::Align::Center }, .hit_test_visible = false }, { rstd::move(empty) });
    auto list_panel = glass(cx::elements({ rstd::move(body), rstd::move(overlay) }))
                          .hit_self(false)
                          .modifier(fill_size());
    return cx::column({ .gap = panel_gap }, { rstd::move(toolbar), cx::column_item({ .weight = 1 }, rstd::move(list_panel)) }).hit_self(false).modifier(fill_size());
}
} // namespace

[[vui::compose]]
auto lists(cx::Borrowed<LevelRows> rows, PageLayout page) -> cx::Element {
    auto search = cx::snapshot(rows->search.value());
    auto filter = String::make(search.value().text.text().trim());
    filter.as_mut_str().make_ascii_lowercase();
    return level_view(rows, rstd::move(filter), page);
}
} // namespace examples::gallery::detail
