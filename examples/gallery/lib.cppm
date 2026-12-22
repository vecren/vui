export module vui.examples.gallery;
import :style;
import :parts;
import :glass;
import :choices;
import :controls;
import :lists;
import :motion;
import :text;
import :canvas_recording;
import :canvas_svg;
import :canvas_workload;
import vui.compose;
import vui.examples;
import rstd;

using namespace vui;
using namespace rstd::prelude;
using namespace rstd::literals;
namespace cx = vui::compose;

export namespace examples::gallery {
enum class Page { Controls, Lists, Motion, Canvas, Text };
}

namespace {
using namespace examples::gallery::detail;
using examples::gallery::Page;

constexpr unsigned tab_count = unsigned(Page::Text) + 1;

auto page_title(Page page) -> ref<str> {
    switch (page) {
    case Page::Controls: return "Controls"_str;
    case Page::Lists: return "Lists"_str;
    case Page::Motion: return "Motion"_str;
    case Page::Canvas: return "Canvas"_str;
    case Page::Text: return "Text"_str;
    }
    return ""_str;
}

struct GalleryLayout {
    static constexpr Scalar sidebar = 182;
    static constexpr Scalar gap = 12;

    static auto wide(Scalar width) -> bool { return width >= 620; }
    static auto inset(Scalar width) -> Scalar { return wide(width) ? 24 : rstd::min(Scalar(14), width / 8); }
    static auto content_width(Scalar width) -> Scalar {
        return width - 2 * inset(width) - (wide(width) ? sidebar : 0);
    }

    auto measure(LayoutMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        const auto width = limits.max_width.unwrap_or(620);
        const auto height = limits.max_height.unwrap_or(480);
        const auto navigation_width = wide(width) ? sidebar : width;
        auto navigation = context.measure_child(usize(0), { Some(Scalar(navigation_width)), Some(Scalar(height)), navigation_width, wide(width) ? height : 0 });
        if (navigation.is_err()) return Err(navigation.unwrap_err());
        const auto top = (wide(width) ? 0 : navigation->height) + inset(width);
        const auto remaining = rstd::cmp::max(Scalar(0), height - top - inset(width));
        const auto content = content_width(width);
        auto title = context.measure_child(usize(1), { Some(Scalar(content)), Some(Scalar(remaining)), content });
        if (title.is_err()) return Err(title.unwrap_err());
        const auto pages_height = rstd::cmp::max(Scalar(0), remaining - title->height - gap);
        auto pages = context.measure_child(usize(2),
                                           { Some(Scalar(content)), Some(Scalar(pages_height)), content, pages_height });
        if (pages.is_err()) return Err(pages.unwrap_err());
        return Ok(Size{width, height});
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        auto navigation = context.desired_child(usize(0));
        if (navigation.is_err()) return Err(navigation.unwrap_err());
        const auto desktop = wide(size.width);
        const auto head = desktop ? 0 : rstd::min(size.height, navigation->height);
        const auto margin = inset(size.width);
        auto placed = context.arrange_child(usize(0),
            {0, 0, desktop ? sidebar : size.width, desktop ? size.height : head});
        if (placed.is_err()) return placed;

        const auto x = margin + (desktop ? sidebar : 0);
        const auto top = rstd::min(size.height, head + margin);
        const auto bottom = rstd::cmp::max(top, size.height - margin);
        const auto width = content_width(size.width);
        auto title = context.desired_child(usize(1));
        if (title.is_err()) return Err(title.unwrap_err());
        const auto height = rstd::min(bottom - top, title->height);
        placed = context.arrange_child(usize(1), {x, top, width, height});
        if (placed.is_err()) return placed;
        const auto pages_top = rstd::min(bottom, top + height + gap);
        return context.arrange_child(usize(2), {x, pages_top, width, bottom - pages_top});
    }
};

struct Tabs {
    UiSession &session;
    state::Cell<Page> selected;
};

struct TabButtons { cx::NodeRef nodes[tab_count]; };

struct TabLayout {
    static constexpr Scalar gap = 6, height = 44;
    bool vertical;

    auto operator==(const TabLayout &) const -> bool = default;

    auto item_width(Scalar width) const -> Scalar {
        return vertical ? width : rstd::cmp::max(Scalar(0), (width - (tab_count - 1) * gap) / tab_count);
    }

    auto measure(LayoutMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        const auto width = limits.max_width.unwrap_or(GalleryLayout::sidebar);
        for (usize i {}; i < context.child_count(); ++i) {
            auto measured = context.measure_child(i, { Some(item_width(width)), Some(Scalar(height)), item_width(width), height });
            if (!measured) return Err(measured.unwrap_err());
        }
        return Ok(Size{width, vertical ? tab_count * height + (tab_count - 1) * gap : height});
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        const auto width = item_width(size.width);
        for (usize i {}; i < context.child_count(); ++i) {
            const auto index = Scalar(i.to_primitive());
            auto placed = context.arrange_child(i, {vertical ? 0 : index * (width + gap),
                                                    vertical ? index * (height + gap) : 0, width, height});
            if (!placed) return placed;
        }
        return Ok(empty{});
    }

    auto prepare(cx::PrepareContext &context, Option<UiId> previous, NodeStyle style)
        -> cx::ComposeResult<UiNodeRef> {
        return Ok(context.layout_adapter(previous, style, *this));
    }
};

struct TabKeys {
    using Node = TabKeys;
    cx::Borrowed<Tabs> tabs;
    TabButtons buttons;
    Page page;
    bool vertical;

    auto create() const -> cx::ComposeResult<Node> { return Ok(Node(*this)); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node = *this;
        return Ok(empty {});
    }

    void handle(EventContext &context, const RoutedEvent &event) {
        if (event.input.type != EventType::KeyDown || event.current != event.target) return;
        const auto previous = vertical ? Key::Up : Key::Left;
        const auto next = vertical ? Key::Down : Key::Right;
        auto index = unsigned(page);
        if (event.input.key == previous) index = (index + tab_count - 1) % tab_count;
        else if (event.input.key == next) index = (index + 1) % tab_count;
        else if (event.input.key == Key::Home || event.input.key == Key::PageUp) index = 0;
        else if (event.input.key == Key::End || event.input.key == Key::PageDown) index = tab_count - 1;
        else return;
        auto id = buttons.nodes[index].id();
        if (id.is_err()) return;
        if (tabs->session.input().request_focus(Some(id.unwrap())).is_err()) return;
        tabs->selected.set(Page(index)).unwrap();
        context.prevent_default();
        context.stop_propagation();
    }
};

auto tab(cx::Borrowed<Tabs> tabs, const TabButtons &buttons, Page page, bool selected, bool desktop)
    -> cx::Element {
    const auto normal = selected ? selected_surface : white(0);
    auto title = label(page_title(page), 14, selected ? foreground : muted, true);
    if (desktop)
        title = cx::stack({ .modifier = fill_size().padding(12), .align = { .y = cx::Align::Center }, .hit_test_visible = false }, { rstd::move(title) });
    auto appearance = ButtonStyleBuilder{}.normal(normal).pressed(pressed_surface).focused(normal).radius(22).build();
    return finished_button(rstd::move(title), [tabs, page] {
               tabs->selected.set(page).unwrap();
           },
                           appearance,
                           selected)
        .modifier(cx::Modifier {}.width(cx::Fill).height(TabLayout::height))
        .reference(buttons.nodes[unsigned(page)])
        .behavior(TabKeys { tabs, buttons, page, desktop });
}

[[vui::compose]]
auto tab_list(cx::Borrowed<Tabs> tabs, Page current, bool desktop, bool show_wordmark) -> cx::Element {
    auto saved = cx::remember_ref<TabButtons>([] { return TabButtons{}; });
    const auto &buttons = *cx::require(saved.get());
    constexpr Scalar padding = 12;
    auto items = cx::elements({
        tab(tabs, buttons, Page::Controls, current == Page::Controls, desktop),
        tab(tabs, buttons, Page::Lists, current == Page::Lists, desktop),
        tab(tabs, buttons, Page::Motion, current == Page::Motion, desktop),
        tab(tabs, buttons, Page::Canvas, current == Page::Canvas, desktop),
        tab(tabs, buttons, Page::Text, current == Page::Text, desktop),
    });
    auto group = cx::element(TabLayout{desktop}, rstd::move(items));
    Vec<cx::Element> sections;
    if (show_wordmark)
        sections.push(label("vui gallery"_str, 20, foreground, true));
    sections.push(rstd::move(group).modifier(cx::Modifier {}.width(cx::Fill)));
    return cx::column({ .modifier = cx::Modifier {}.background(navigation_surface).padding(padding),
                        .gap = desktop ? Scalar(26) : Scalar(10),
                        .align = desktop ? cx::Align::Start : cx::Align::Center },
                      rstd::move(sections));
}

auto tab_panel(Page page, Page current, cx::Element content) -> cx::Element {
    return cx::Stack { rstd::move(content) }.style(NodeStyleBuilder {}.visible(page == current).build()).hit_self(false).modifier(fill_size());
}

[[vui::compose]]
auto gallery_content(cx::Borrowed<Tabs> tabs, cx::Borrowed<LevelRows> rows, cx::NodeRef picture,
                     cx::Borrowed<state::Cell<bool>> dialog_open, state::Value<Insets> insets,
                     const TextEdit &controls_edit, cx::Borrowed<ChoiceState> choices, state::Value<Scalar> width,
                     state::Value<Scalar> height, bool show_wordmark,
                     cx::Borrowed<state::Cell<CanvasOptions>> canvas_options,
                     cx::Borrowed<CanvasRecording> canvas_recording) -> cx::Element {
    const auto current = cx::read(tabs->selected.value());
    const auto available = cx::read(width);
    const auto content_width = GalleryLayout::content_width(available);

    auto controls_page = controls(dialog_open, controls_edit, content_width);
    auto lists_page = lists(rows);
    auto motion_page = motion(cx::borrow(tabs->session), picture, content_width);
    cx::Element canvas_page = cx::Stack{};
    if (current == Page::Canvas) {
        auto workload = canvas_workload(canvas_options, canvas_recording, content_width);
        canvas_page = workload;
    }
    cx::Element text_examples = cx::Stack{};
    if (current == Page::Text)
        text_examples = text_page(content_width);
    auto panels =
        cx::Stack {
            tab_panel(Page::Controls, current, controls_page),
            tab_panel(Page::Lists, current, lists_page),
            tab_panel(Page::Motion, current, motion_page),
            tab_panel(Page::Canvas, current, rstd::move(canvas_page)),
            tab_panel(Page::Text, current, rstd::move(text_examples)),
        }
            .hit_self(false)
            .modifier(fill_size());
    auto navigation = tab_list(tabs, current, GalleryLayout::wide(available), show_wordmark);
    auto body = layout_part(GalleryLayout {}, cx::elements({
                                                  rstd::move(navigation),
                                                  label(page_title(current), 30, foreground, true),
                                                  rstd::move(panels),
                                              }))
                    .hit_self(false)
                    .modifier(fill_size());
    auto menu = choice_overlay(choices, height);
    auto dialog = controls_dialog(dialog_open, insets, controls_edit);
    auto host = cx::popup_host(rstd::move(body), { menu, dialog }).hit_self(false).modifier(fill_size());
    return cx::provide({gallery_choice_state.provides(Some(choices))}, rstd::move(host));
}
} // namespace

export namespace examples::gallery {
class View {
    UiSession &session_;
    UiId background_, top_bar_, root_;
    Option<UiId> caption_root_;
    cx::NodeRef picture_;
    state::Graph graph_;
    LevelRows rows_{graph_};
    Tabs tabs_;
    state::Cell<Scalar> width_{graph_.cell(Scalar(0)).unwrap()};
    state::Cell<Scalar> height_{graph_.cell(Scalar(0)).unwrap()};
    state::Cell<bool> dialog_open_{graph_.cell(false).unwrap()};
    state::Cell<Insets> dialog_insets_{graph_.cell(Insets{}).unwrap()};
    TextEdit controls_edit_{TextEdit::create(""_str, {.single_line = true}).unwrap()};
    ChoiceState choices_{graph_.cell(ActiveChoice{}).unwrap()};
    state::Cell<CanvasOptions> canvas_options_;
    CanvasRecording canvas_recording_;
    Option<cx::Composition> composition_, caption_composition_;

  public:
    static constexpr Serial canvas_warmup_frames = detail::canvas_warmup;
    using CanvasScene = detail::CanvasScene;
    using SvgSample = detail::SvgSample;
    struct CanvasLaunch {
        Index particles{detail::canvas_loads[1]};
        CanvasScene scene{CanvasScene::Particles};
        SvgSample svg_sample{SvgSample::Fill};
    };

    static auto supports_canvas_load(Index count) -> bool {
        for (auto load : detail::canvas_loads)
            if (count == load) return true;
        return false;
    }

    explicit View(UiSession &session, Option<CanvasLaunch> canvas = {}, Page initial_page = Page::Controls)
        : session_(session),
          tabs_{session_, graph_.cell(canvas ? Page::Canvas : initial_page).unwrap()},
          canvas_options_(graph_.cell(CanvasOptions{.particles = canvas ? canvas->particles : detail::canvas_loads[1],
                                                    .scene = canvas ? canvas->scene : CanvasScene::Particles,
                                                    .svg = {.sample = canvas ? canvas->svg_sample : SvgSample::Fill}}).unwrap()) {}

    auto mount(Option<cx::Element> caption = {}) -> Result<empty, UiError> {
        auto &ui = session_.document();
        auto background = ui.create<Stack>(NodeStyleBuilder {}.background(detail::canvas).hit_self(false).build());
        if (background.is_err()) return Err(background.unwrap_err());
        background_ = background.unwrap();
        auto painted = ui.install_paint(background_, BackdropPaint{});
        if (painted.is_err()) return painted;
        auto top = ui.append<Rectangle>(background_, NodeStyleBuilder{}.background(navigation_surface).hit_test_visible(false).build());
        if (top.is_err()) return Err(top.unwrap_err());
        top_bar_ = top.unwrap();
        auto root = ui.append<Stack>(background_, NodeStyleBuilder {}.hit_self(false).build());
        if (root.is_err()) return Err(root.unwrap_err());
        root_ = root.unwrap();
        if (caption) {
            auto chrome = ui.append<Stack>(background_, NodeStyleBuilder {}.hit_self(false).build());
            if (chrome.is_err())
                return Err(chrome.unwrap_err());
            caption_root_ = Some(chrome.unwrap());
        }
        auto mounted = ui.mount(background_);
        if (mounted.is_err()) return mounted;

        auto made = cx::Composition::create(session_, root_);
        if (made.is_err()) return Err(UiError::LayoutFailed);
        auto composition = made.unwrap();
        auto content = gallery_content(cx::borrow(tabs_), cx::borrow(rows_), picture_, cx::borrow(dialog_open_),
                                       dialog_insets_.value(), controls_edit_, cx::borrow(choices_), width_.value(),
                                       height_.value(), caption_root_.is_none(), cx::borrow(canvas_options_),
                                       cx::borrow(canvas_recording_));
        auto applied = composition.set_content(rstd::move(content));
        if (applied.is_err()) return Err(UiError::PaintFailed);
        composition_ = Some(rstd::move(composition));
        if (caption_root_) {
            auto made_caption = cx::Composition::create(session_, *caption_root_);
            if (made_caption.is_err())
                return Err(UiError::LayoutFailed);
            auto chrome = made_caption.unwrap();
            if (chrome.set_content(rstd::move(caption).unwrap()).is_err())
                return Err(UiError::PaintFailed);
            caption_composition_ = Some(rstd::move(chrome));
        }
        return Ok(empty{});
    }

    auto resize(Size surface, Rect viewport) -> Result<empty, UiError> {
        auto &ui = session_.document();
        auto resized = ui.set_layout(background_, LayoutStyleBuilder{}.width(surface.width).height(surface.height).build());
        if (resized.is_err()) return resized;
        resized = ui.set_layout(top_bar_, LayoutStyleBuilder{}.width(surface.width).height(viewport.y).build());
        if (resized.is_err()) return resized;
        if (caption_root_) {
            resized =
                ui.set_layout(*caption_root_, LayoutStyleBuilder{}.width(surface.width).height(viewport.y).build());
            if (resized.is_err())
                return resized;
        }
        const auto width = rstd::min(Scalar(1000), viewport.width);
        resized = ui.set_layout(root_, LayoutStyleBuilder{}.width(width).height(viewport.height).build());
        if (resized.is_err()) return resized;
        auto moved = ui.set_transform(root_, {1, 0, 0, 1,
            viewport.x + (viewport.width - width) / 2, viewport.y});
        if (moved.is_err()) return moved;
        if (width_.set(width).is_err()) return Err(UiError::InvalidValue);
        if (height_.set(viewport.height).is_err()) return Err(UiError::InvalidValue);
        const auto insets = caption_root_ ? Insets{} : examples::content_insets(surface, viewport);
        return dialog_insets_.set(insets).is_ok() ? Result<empty, UiError>(Ok(empty{}))
                                                  : Result<empty, UiError>(Err(UiError::InvalidValue));
    }

    auto popup_open() const -> bool {
        const auto dialog = state::read(dialog_open_.value());
        const auto menu = state::read(choices_.value());
        return (dialog.is_ok() && dialog->value()) || (menu.is_ok() && bool(menu->value().request));
    }

    auto title() const -> String {
        auto selected = state::read(tabs_.selected.value()).unwrap();
        if (selected.value() == Page::Canvas) {
            auto options = state::read(canvas_options_.value()).unwrap();
            return rstd::format("{} · {}", page_title(selected.value()), canvas_title(options.value()));
        }
        return String::make(page_title(selected.value()));
    }

    auto dismiss_dialog() -> bool {
        auto open = state::read(dialog_open_.value());
        if (open.is_ok() && open->value()) return dialog_open_.set(false).is_ok();
        auto menu = state::read(choices_.value());
        return menu.is_ok() && menu->value().request && choices_.set(ActiveChoice{}).is_ok();
    }

    auto status() -> Result<empty, UiError> {
        if (composition_.is_none()) return Err(UiError::InvalidValue);
        if (caption_composition_) {
            auto checked = examples::composition_status(*caption_composition_);
            if (checked.is_err())
                return checked;
        }
        return examples::composition_status(*composition_);
    }
    auto picture() const -> cx::ComposeResult<UiId> { return picture_.id(); }
    auto canvas_paint_time() const -> CpuTiming { return canvas_recording_.paint; }
};
} // namespace examples::gallery
