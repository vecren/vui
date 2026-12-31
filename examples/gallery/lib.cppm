export module vui.examples.gallery;
#if (defined(__linux__) || defined(_WIN32) || defined(__APPLE__)) && !defined(__ANDROID__) && !LITO_FEAT_WEBGPU
#define VUI_GALLERY_PORTALS 1
import :portals;
#else
#define VUI_GALLERY_PORTALS 0
#endif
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
enum class Page { Controls,
                  Lists,
                  Motion,
                  Canvas,
                  Text,
#if VUI_GALLERY_PORTALS
                  Portals,
#endif
                  Count };
}

namespace {
using namespace examples::gallery::detail;
using examples::gallery::Page;

constexpr unsigned tab_count = unsigned(Page::Count);

auto page_title(Page page) -> ref<str> {
    switch (page) {
    case Page::Controls:
        return "Controls"_str;
    case Page::Lists:
        return "Lists"_str;
    case Page::Motion:
        return "Motion"_str;
    case Page::Canvas:
        return "Canvas"_str;
    case Page::Text:
        return "Text"_str;
#if VUI_GALLERY_PORTALS
    case Page::Portals:
#if defined(__linux__)
        return "Portals"_str;
#else
        return "Services"_str;
#endif
#endif
    case Page::Count:
        break;
    }
    return ""_str;
}

struct GalleryLayout {
    Scalar sidebar, inset, gap, content_width;
    explicit GalleryLayout(Scalar width)
        : sidebar(width >= 960 ? 200 : width >= 620 ? 64
                                                    : 0),
          inset(width >= 960 ? 32 : width >= 620 ? 20
                                                 : rstd::min(Scalar(17), width / 8)),
          gap(width >= 960 ? 24 : 16),
          content_width(width - sidebar - 2 * inset) {}

    auto desktop() const -> bool { return sidebar == 200; }
};

struct Tabs {
    UiSession &session;
    state::Cell<Page> selected;
    state::Cell<bool> drawer;
#if VUI_GALLERY_PORTALS
    rstd::rc::Rc<PortalPanel> portals;
#endif
};

struct TabButtons {
    cx::NodeRef nodes[tab_count];
};

struct TabKeys {
    using Node = TabKeys;
    cx::Borrowed<Tabs> tabs;
    TabButtons buttons;
    Page page;

    auto create() const -> cx::ComposeResult<Node> { return Ok(Node(*this)); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node = *this;
        return Ok(empty {});
    }

    void handle(EventContext &context, const RoutedEvent &event) {
        if (event.input.type != EventType::KeyDown || event.current != event.target)
            return;
        const auto previous = Key::Up;
        const auto next = Key::Down;
        auto index = unsigned(page);
        if (event.input.key == previous)
            index = (index + tab_count - 1) % tab_count;
        else if (event.input.key == next)
            index = (index + 1) % tab_count;
        else if (event.input.key == Key::Home || event.input.key == Key::PageUp)
            index = 0;
        else if (event.input.key == Key::End || event.input.key == Key::PageDown)
            index = tab_count - 1;
        else
            return;
        auto id = buttons.nodes[index].id();
        if (id.is_err())
            return;
        if (tabs->session.input().request_focus(Some(id.unwrap())).is_err())
            return;
        tabs->selected.set(Page(index)).unwrap();
        context.prevent_default();
        context.stop_propagation();
    }
};

auto page_icon(Page page) -> Glyph {
    switch (page) {
    case Page::Controls:
        return Glyph::Controls;
    case Page::Lists:
        return Glyph::Lists;
    case Page::Motion:
        return Glyph::Motion;
    case Page::Canvas:
        return Glyph::Canvas;
    case Page::Text:
        return Glyph::Text;
#if VUI_GALLERY_PORTALS
    case Page::Portals:
        return Glyph::Portals;
#endif
    case Page::Count:
        break;
    }
    return Glyph::Menu;
}

auto tab(cx::Borrowed<Tabs> tabs, const TabButtons &buttons, Page page, bool selected, bool rail) -> cx::Element {
    const auto normal = selected ? selected_surface : white(0);
    const auto ink = selected ? accent : muted;
    auto title = icon(page_icon(page), ink);
    if (!rail)
        title = cx::row({ .modifier = fill_size().padding(Insets { 14, 0, 14, 0 }), .gap = 14, .align = cx::Align::Center, .hit_test_visible = false },
                        { rstd::move(title), label(page_title(page), 14, ink, true) });
    auto appearance = ButtonStyleBuilder {}.normal(normal).pressed(pressed_surface).focused(normal).radius(9).build();
    auto button = finished_button(rstd::move(title), [tabs, page] {
                      tabs->selected.set(page).unwrap();
                      tabs->drawer.set(false).unwrap();
                  },
                                  appearance,
                                  false)
                      .modifier(cx::Modifier {}.width(cx::Fill).height(44))
                      .reference(buttons.nodes[unsigned(page)])
                      .behavior(TabKeys { tabs, buttons, page });
    auto semantics = Button::default_semantics();
    semantics.role = SemanticsRole::Tab;
    semantics.selected = Some(bool(selected));
    semantics.label = String::make(page_title(page));
    return cx::with_semantics(rstd::move(button), rstd::move(semantics));
}

[[vui::compose]]
auto tab_list(cx::Borrowed<Tabs> tabs, Page current, bool rail, bool drawer, Scalar height) -> cx::Element {
    auto saved = cx::remember_ref<TabButtons>([] {
        return TabButtons {};
    });
    const auto &buttons = *cx::require(saved.get());
    Vec<cx::Element> items;
    for (unsigned index = 0; index < tab_count; ++index)
        items.push(tab(tabs, buttons, Page(index), current == Page(index), rail));
    Vec<cx::Element> sections;
    if (!rail)
        sections.push(cx::row({ .modifier = cx::Modifier {}.height(40).padding(Insets { 14, 0, 14, 0 }), .align = cx::Align::Center },
                              { label("Vui Gallery"_str, 18, foreground, true) }));
    sections.push(cx::column({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = 4 }, rstd::move(items)));
    if (!rail && !drawer)
        sections.push(cx::row({ .modifier = cx::Modifier {}.padding(Insets { 14, 0, 14, 0 }), .gap = 6, .align = cx::Align::Center },
                              { keycap("↑"_str), keycap("↓"_str), label("Navigate"_str, 12, muted) }));
    auto inset = rail ? Insets { 10, 18, 10, 18 } : Insets { 16, 32, 16, 32 };
    auto content = cx::column({ .modifier = cx::Modifier {}.width(cx::Fill).padding(inset), .gap = 24 }, rstd::move(sections));
    auto scroll = cx::scroll_view(rstd::move(content), touch_scroll()).modifier(fill_size());
    if (drawer)
        return glass(cx::elements({ rstd::move(scroll) }), GlassSurface::Drawer, 0)
            .modifier(cx::Modifier {}.size(200, height));
    if (rail)
        return glass(cx::elements({ rstd::move(scroll) }), GlassSurface::Rail, 0).modifier(fill_size());
    return scroll;
}

auto tab_panel(Page page, Page current, cx::Element content) -> cx::Element {
    return cx::Stack { rstd::move(content) }.style(NodeStyleBuilder {}.visible(page == current).build()).hit_self(false).modifier(fill_size());
}

[[vui::compose]]
auto gallery_content(cx::Borrowed<Tabs> tabs, cx::Borrowed<LevelRows> rows, cx::NodeRef picture,
                     cx::Borrowed<state::Cell<bool>> dialog_open, state::Value<Insets> insets,
                     const TextEdit &controls_edit, cx::Borrowed<ChoiceState> choices, state::Value<Scalar> width,
                     state::Value<Scalar> height,
                     cx::Borrowed<state::Cell<CanvasOptions>> canvas_options,
                     cx::Borrowed<CanvasRecording> canvas_recording) -> cx::Element {
    const auto current = cx::read(tabs->selected.value());
    const auto available = cx::read(width);
    const GalleryLayout layout(available);
    const PageLayout page { layout.content_width, { .bottom = layout.inset } };
    const auto extent = cx::read(height);
    const auto drawer = cx::read(tabs->drawer.value());
    auto settings = cx::state(ControlSettings {});

    auto controls_page = controls(settings, dialog_open, controls_edit, page);
    auto lists_page = lists(rows, page);
    auto motion_page = motion(cx::borrow(tabs->session), picture, page);
    cx::Element canvas_page = cx::Stack {};
    if (current == Page::Canvas) {
        auto workload = canvas_workload(canvas_options, canvas_recording, page);
        canvas_page = workload;
    }
    cx::Element selected_page = cx::Stack {}.hit_self(false);
    if (current == Page::Text)
        selected_page = text_page(page);
#if VUI_GALLERY_PORTALS
    if (current == Page::Portals)
        selected_page = portal_page(tabs->portals.downgrade(), page);
#endif
    auto panels =
        cx::Stack {
            tab_panel(Page::Controls, current, controls_page),
            tab_panel(Page::Lists, current, lists_page),
            tab_panel(Page::Motion, current, motion_page),
            tab_panel(Page::Canvas, current, rstd::move(canvas_page)),
            rstd::move(selected_page),
        }
            .hit_self(false)
            .modifier(fill_size());
    auto title = label(page_title(current), layout.desktop() ? 30 : layout.sidebar ? 25
                                                                                   : 23,
                       foreground,
                       true);
    if (!layout.sidebar) {
        auto open = finished_button(icon(Glyph::Menu, foreground), [tabs] {
                        tabs->drawer.set(true).unwrap();
                    },
                                    ButtonStyleBuilder {}.normal(white(0)).focused(control_surface).pressed(pressed_surface).radius(8).build(),
                                    false)
                        .modifier(cx::Modifier {}.size(36, 40));
        title = cx::row({ .gap = 6, .align = cx::Align::Center },
                        { cx::with_semantics(rstd::move(open), { .role = SemanticsRole::Button, .label = "Navigation"_Str }), rstd::move(title) });
    }
    cx::Element tools = cx::Stack {}.hit_self(false);
    if (current == Page::Canvas)
        tools = scene_selector(canvas_options, page.width);
    if (current == Page::Controls)
        tools = controls_actions(settings, dialog_open, controls_edit, page.width);
#if VUI_GALLERY_PORTALS
    if (current == Page::Portals)
        tools = label(tabs->portals->platform_label(layout.sidebar), 12, muted);
#endif
    const Insets padding { layout.inset, layout.inset, layout.inset, 0 };
    auto main = cx::column({ .modifier = fill_size().padding(padding), .gap = layout.gap, .hit_self = false },
                           { split(rstd::move(title), rstd::move(tools), 40), cx::column_item({ .weight = 1 }, rstd::move(panels)) });
    auto navigation = layout.sidebar ? tab_list(tabs, current, layout.sidebar == 64, false, extent) : cx::Stack {}.hit_self(false);
    auto body = cx::row({ .modifier = fill_size(), .hit_self = false },
                        { rstd::move(navigation).modifier(cx::Modifier {}.width(layout.sidebar).height(cx::Fill)),
                          cx::row_item({ .weight = 1 }, rstd::move(main)) });
    auto menu = choice_overlay(choices, height);
    auto dialog = controls_dialog(dialog_open, insets, controls_edit);
    Vec<cx::Element> overlays = cx::elements({ menu, dialog });
    if (drawer && !layout.sidebar) {
        cx::PopupOptions options;
        options.content_insets = cx::read(insets);
        options.point_placement = Some(cx::PopupPointPlacement { .position = { 0, 0 } });
        options.backdrop = { 0, 0, 0, .45f };
        overlays.push(cx::dialog(tab_list(tabs, current, false, true, extent), [tabs](PopupCloseReason) {
            tabs->drawer.set(false).unwrap();
        },
                                 rstd::move(options)));
    }
    auto host = cx::popup_host(rstd::move(body), rstd::move(overlays)).hit_self(false).modifier(fill_size());
    return cx::provide({ gallery_choice_state.provides(Some(choices)) }, rstd::move(host));
}
} // namespace

export namespace examples::gallery {
class View {
    UiSession &session_;
    UiId background_, top_bar_, root_;
    Option<UiId> caption_root_;
    cx::NodeRef picture_;
    state::Graph graph_;
    LevelRows rows_ { graph_ };
    Tabs tabs_;
    state::Cell<Rect> desktop_content_ { graph_.cell(Rect {}).unwrap() };
    state::Cell<Scalar> width_ { graph_.cell(Scalar(0)).unwrap() };
    state::Cell<Scalar> height_ { graph_.cell(Scalar(0)).unwrap() };
    state::Cell<bool> dialog_open_ { graph_.cell(false).unwrap() };
    state::Cell<Insets> dialog_insets_ { graph_.cell(Insets {}).unwrap() };
    TextEdit controls_edit_ { TextEdit::create(""_str, { .single_line = true }).unwrap() };
    ChoiceState choices_ { graph_.cell(ActiveChoice {}).unwrap() };
    state::Cell<CanvasOptions> canvas_options_;
    CanvasRecording canvas_recording_;
    Option<cx::Composition> composition_, caption_composition_;

  public:
    static constexpr Serial canvas_warmup_frames = detail::canvas_warmup;
    using CanvasScene = detail::CanvasScene;
    using SvgSample = detail::SvgSample;
    struct CanvasLaunch {
        Index particles { detail::canvas_loads[1] };
        CanvasScene scene { CanvasScene::Particles };
        SvgSample svg_sample { SvgSample::Fill };
    };

    static auto supports_canvas_load(Index count) -> bool {
        for (auto load : detail::canvas_loads)
            if (count == load)
                return true;
        return false;
    }

#if VUI_GALLERY_PORTALS
    explicit View(UiSession &session, host::Application &app, Option<CanvasLaunch> canvas = {}, Page initial_page = Page::Controls)
        : session_(session), tabs_ { session_, graph_.cell(canvas ? Page::Canvas : initial_page).unwrap(), graph_.cell(false).unwrap(), rstd::rc::make_rc<PortalPanel>(app, graph_) },
#else
    explicit View(UiSession &session, Option<CanvasLaunch> canvas = {}, Page initial_page = Page::Controls)
        : session_(session),
          tabs_ { session_, graph_.cell(canvas ? Page::Canvas : initial_page).unwrap(), graph_.cell(false).unwrap() },
#endif
          canvas_options_(graph_.cell(CanvasOptions { .particles = canvas ? canvas->particles : detail::canvas_loads[1],
                                                      .scene = canvas ? canvas->scene : CanvasScene::Particles,
                                                      .svg = { .sample = canvas ? canvas->svg_sample : SvgSample::Fill } })
                              .unwrap()) {
    }

    auto mount(Option<cx::Element> caption = {}) -> Result<empty, UiError> {
        auto &ui = session_.document();
        auto background = ui.create<Stack>(NodeStyleBuilder {}.hit_self(false).build());
        if (background.is_err())
            return Err(background.unwrap_err());
        background_ = background.unwrap();
        auto painted = ui.install_paint(background_, BackdropPaint { desktop_content_.value() });
        if (painted.is_err())
            return painted;
        auto top = ui.append<Rectangle>(background_, NodeStyleBuilder {}.background(navigation_surface).hit_test_visible(false).build());
        if (top.is_err())
            return Err(top.unwrap_err());
        top_bar_ = top.unwrap();
        auto root = ui.append<Stack>(background_, NodeStyleBuilder {}.hit_self(false).build());
        if (root.is_err())
            return Err(root.unwrap_err());
        root_ = root.unwrap();
        if (caption) {
            auto chrome = ui.append<Stack>(background_, NodeStyleBuilder {}.hit_self(false).build());
            if (chrome.is_err())
                return Err(chrome.unwrap_err());
            caption_root_ = Some(chrome.unwrap());
        }
        auto mounted = ui.mount(background_);
        if (mounted.is_err())
            return mounted;

        auto made = cx::Composition::create(session_, root_);
        if (made.is_err())
            return Err(UiError::LayoutFailed);
        auto composition = made.unwrap();
        auto content = gallery_content(cx::borrow(tabs_), cx::borrow(rows_), picture_, cx::borrow(dialog_open_), dialog_insets_.value(), controls_edit_, cx::borrow(choices_), width_.value(), height_.value(), cx::borrow(canvas_options_), cx::borrow(canvas_recording_));
        auto applied = composition.set_content(rstd::move(content));
        if (applied.is_err())
            return Err(UiError::PaintFailed);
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
        return Ok(empty {});
    }

    auto resize(Size surface, Rect viewport) -> Result<empty, UiError> {
        auto &ui = session_.document();
        auto resized = ui.set_layout(background_, LayoutStyleBuilder {}.width(surface.width).height(surface.height).build());
        if (resized.is_err())
            return resized;
        resized = ui.set_layout(top_bar_, LayoutStyleBuilder {}.width(surface.width).height(viewport.y).build());
        if (resized.is_err())
            return resized;
        if (caption_root_) {
            resized =
                ui.set_layout(*caption_root_, LayoutStyleBuilder {}.width(surface.width).height(viewport.y).build());
            if (resized.is_err())
                return resized;
        }
        const auto width = rstd::min(Scalar(1440), viewport.width);
        const Scalar x = viewport.x + (viewport.width - width) / 2;
        const GalleryLayout layout(width);
        if (layout.sidebar && state::read(tabs_.drawer.value()).unwrap().value())
            tabs_.drawer.set(false).unwrap();
        resized = ui.set_layout(root_, LayoutStyleBuilder {}.width(width).height(viewport.height).build());
        if (resized.is_err())
            return resized;
        auto moved = ui.set_transform(root_, { 1, 0, 0, 1, x, viewport.y });
        if (moved.is_err())
            return moved;
        const auto content = layout.desktop() ? Rect { x + layout.sidebar + layout.inset, viewport.y, layout.content_width, viewport.height } : Rect {};
        if (desktop_content_.set(content).is_err())
            return Err(UiError::InvalidValue);
        if (width_.set(width).is_err())
            return Err(UiError::InvalidValue);
        if (height_.set(viewport.height).is_err())
            return Err(UiError::InvalidValue);
        const auto insets = caption_root_ ? Insets {} : examples::content_insets(surface, viewport);
        return dialog_insets_.set(insets).is_ok() ? Result<empty, UiError>(Ok(empty {}))
                                                  : Result<empty, UiError>(Err(UiError::InvalidValue));
    }

    auto popup_open() const -> bool {
        const auto dialog = state::read(dialog_open_.value());
        const auto menu = state::read(choices_.value());
        return state::read(tabs_.drawer.value()).unwrap().value() || (dialog.is_ok() && dialog->value()) || (menu.is_ok() && bool(menu->value().request));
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
        if (state::read(tabs_.drawer.value()).unwrap().value())
            return tabs_.drawer.set(false).is_ok();
        auto open = state::read(dialog_open_.value());
        if (open.is_ok() && open->value())
            return dialog_open_.set(false).is_ok();
        auto menu = state::read(choices_.value());
        return menu.is_ok() && menu->value().request && choices_.set(ActiveChoice {}).is_ok();
    }

    auto status() -> Result<empty, UiError> {
        if (composition_.is_none())
            return Err(UiError::InvalidValue);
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
