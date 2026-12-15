export module vui.examples.gallery.app:desktop;
import vui.examples.gallery;
import vui.examples;
import vui.compose;
import vui.compose.window_caption;
import vui.host.chrome;
import rstd;

using namespace vui;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace {
using Gallery = examples::gallery::View;
using examples::gallery::Page;
namespace cx = vui::compose;
constexpr Scalar caption_height = 34;

auto caption_button(const cx::WindowCaptionButton &button) -> cx::Element {
    using Action = cx::WindowCaptionAction;
    auto glyph = "×"_str, name = "Close window"_str;
    switch (button.action) {
    case Action::Minimize:
        glyph = "−"_str;
        name = "Minimize window"_str;
        break;
    case Action::Maximize:
        glyph = "□"_str;
        name = "Maximize window"_str;
        break;
    case Action::Restore:
        glyph = "❐"_str;
        name = "Restore window"_str;
        break;
    case Action::Close:
        break;
    }
    const auto ink = Color::from_srgba8(246, 246, 246, button.enabled ? 255 : 125).unwrap();
    auto title = cx::text(glyph)
                     .color(ink)
                     .format(TextFormatBuilder{}.family("Noto Sans"_str).size(17).build())
                     .style(NodeStyleBuilder{}
                                .horizontal(Alignment::Center)
                                .vertical(Alignment::Center)
                                .hit_test_visible(false)
                                .build());
    const auto highlight =
        button.action == Action::Close ? Color::from_srgba8(152, 41, 49).unwrap() : Color{.12, .12, .12, .12};
    auto style = ButtonStyleBuilder{}.normal({0, 0, 0, 0}).pressed(highlight).focused(highlight).radius(5).build();
    auto action =
        cx::button(rstd::move(title), button.activate, style)
            .style(NodeStyleBuilder{}.width(38).height(28).vertical(Alignment::Center).enabled(button.enabled).build());
    if (button.reference)
        action = rstd::move(action).reference(*button.reference);
    auto semantics = Button::default_semantics();
    semantics.label = String::make(name);
    return cx::with_semantics(rstd::move(action), rstd::move(semantics));
}

[[vui::compose]]
auto caption_view(cx::Borrowed<host::WindowCaption> caption) -> cx::Element {
    const auto state = cx::read(caption->value());
    if (!state.visible)
        return cx::Stack{}.hit_self(false);
    auto controls = caption->controls(state);
    Vec<cx::Element> buttons;
    for (const auto &button : *controls.buttons)
        buttons.push(caption_button(button));
    auto title = cx::text("vui gallery"_str)
                     .color(Color::from_srgba8(246, 246, 246).unwrap())
                     .format(TextFormatBuilder{}.family("Noto Sans"_str).size(13).bold(true).build())
                     .style(NodeStyleBuilder{}
                                .horizontal(Alignment::Stretch)
                                .vertical(Alignment::Center)
                                .padding(8)
                                .hit_test_visible(false)
                                .build())
                     .weight(1);
    return cx::Row{rstd::move(title), cx::Row{rstd::move(buttons)}.gap(1).reference(controls.buttons_region)}
        .style(
            NodeStyleBuilder{}.horizontal(Alignment::Stretch).height(caption_height).padding(3).hit_self(false).build())
        .reference(controls.drag_region);
}

auto parse_args(int argc, char **argv, Option<Gallery::CanvasLaunch> &canvas, unsigned &limit, bool &clip_elision,
                bool &diagnostics, bool &client_decoration, Page &initial_page) -> bool {
    int remaining = 1;
    for (int i = 1; i < argc; ++i) {
        const auto argument = rstd::ffi::CStr::from_ptr(argv[i]).to_str().unwrap_or(""_str);
        if (argument == "--diagnostics"_str)
            diagnostics = true;
        else if (argument == "--csd"_str)
            client_decoration = true;
        else if (argument == "--lists"_str)
            initial_page = Page::Lists;
        else if (argument == "--text"_str || argument == "--rich-text"_str)
            initial_page = Page::Text;
        else
            argv[remaining++] = argv[i];
    }
    argc = remaining;
    argv[argc] = nullptr;
    if (argc < 2 || rstd::ffi::CStr::from_ptr(argv[1]).to_str().unwrap_or(""_str) != "--canvas"_str)
        return examples::frame_limit(argc, argv, limit);
    if (initial_page != Page::Controls) {
        rstd::io::eprintln("choose one page with --canvas, --lists or --text");
        return false;
    }
    if (argc > 3 && rstd::ffi::CStr::from_ptr(argv[argc - 1]).to_str().unwrap_or(""_str) == "--clip-elision"_str) {
        clip_elision = true;
        --argc;
    }
    if (argc == 3 || argc == 4) {
        const auto name = rstd::ffi::CStr::from_ptr(argv[2]).to_str().unwrap_or(""_str);
        if (name == "fourier"_str) canvas = Some(Gallery::CanvasLaunch{.scene = Gallery::CanvasScene::Fourier});
        else if (name == "cube"_str) canvas = Some(Gallery::CanvasLaunch{.scene = Gallery::CanvasScene::Cube});
        else if (name == "svg"_str) canvas = Some(Gallery::CanvasLaunch{.scene = Gallery::CanvasScene::Svg});
        else if (name == "svg-caps"_str)
            canvas = Some(Gallery::CanvasLaunch{.scene = Gallery::CanvasScene::Svg, .svg_sample = Gallery::SvgSample::Caps});
        else if (name == "svg-joins"_str)
            canvas = Some(Gallery::CanvasLaunch{.scene = Gallery::CanvasScene::Svg, .svg_sample = Gallery::SvgSample::Joins});
        else if (name == "svg-gradients"_str)
            canvas = Some(Gallery::CanvasLaunch{.scene = Gallery::CanvasScene::Svg, .svg_sample = Gallery::SvgSample::Gradients});
        else if (name == "svg-use"_str)
            canvas = Some(Gallery::CanvasLaunch{.scene = Gallery::CanvasScene::Svg, .svg_sample = Gallery::SvgSample::Use});
        else if (name == "svg-clips"_str)
            canvas = Some(Gallery::CanvasLaunch{.scene = Gallery::CanvasScene::Svg, .svg_sample = Gallery::SvgSample::Clips});
        else if (name == "svg-composite"_str)
            canvas = Some(Gallery::CanvasLaunch{.scene = Gallery::CanvasScene::Svg, .svg_sample = Gallery::SvgSample::Composite});
        else if (name == "svg-stroke"_str)
            canvas = Some(Gallery::CanvasLaunch{.scene = Gallery::CanvasScene::Svg, .svg_sample = Gallery::SvgSample::Stroke});
        else if (name == "svg-effects"_str)
            canvas = Some(Gallery::CanvasLaunch{.scene = Gallery::CanvasScene::Svg, .svg_sample = Gallery::SvgSample::Effects});
        else if (name == "gradient"_str)
            canvas = Some(Gallery::CanvasLaunch{.scene = Gallery::CanvasScene::Gradient});
        else if (name == "spirv"_str)
            canvas = Some(Gallery::CanvasLaunch{.scene = Gallery::CanvasScene::Spirv});
        else {
            auto count = rstd::from_str<u32>(name);
            if (count.is_ok() && Gallery::supports_canvas_load(count->to_primitive()))
                canvas = Some(Gallery::CanvasLaunch{.particles = count->to_primitive()});
        }
        if (canvas) {
            char *frames[]{argv[0], argv[3]};
            return examples::frame_limit(argc - 2, frames, limit);
        }
    }
    rstd::io::eprintln("usage: vui-gallery --canvas <256|1024|4096|fourier|cube|gradient|spirv|svg|svg-caps|svg-joins|"
                      "svg-gradients|svg-use|svg-clips|svg-composite|svg-stroke|svg-effects> "
                      "[frame-count] [--clip-elision] [--diagnostics] [--csd]");
    return false;
}

struct CanvasProfile {
    Option<gpu::DrawStats> draws;
    VkExtent2D extent{};
    Serial completed{}, timed{}, gpu_samples{};
    CpuTiming prepare, resolve, visibility, record;
    double gpu_nanoseconds{};

    void observe(const host::RenderSnapshot &snapshot) {
        if (!snapshot.draws || (draws && draws->frame.id == snapshot.draws->frame.id)) return;
        draws = snapshot.draws;
        extent = snapshot.extent;
        if (++completed <= Gallery::canvas_warmup_frames || !snapshot.timings ||
            snapshot.timings->frame.id != draws->frame.id) return;
        const auto &time = *snapshot.timings;
        ++timed;
        prepare.add(time.prepare);
        resolve.add(time.resolve);
        visibility.add(time.visibility);
        record.add(time.record);
        if (time.gpu_status == gpu::GpuTimingStatus::Available && time.gpu_nanoseconds) {
            ++gpu_samples;
            gpu_nanoseconds += *time.gpu_nanoseconds;
        }
    }

    void report(Gallery::CanvasLaunch launch, CpuTiming paint) const {
        if (!draws) return;
        auto workload = [&] {
            switch (launch.scene) {
            case Gallery::CanvasScene::Fourier: return String::make("scene=fourier"_str);
            case Gallery::CanvasScene::Cube: return String::make("scene=cube"_str);
            case Gallery::CanvasScene::Gradient: return String::make("scene=gradient"_str);
            case Gallery::CanvasScene::Spirv: return String::make("scene=spirv"_str);
            case Gallery::CanvasScene::Svg: return String::make("scene=svg"_str);
            case Gallery::CanvasScene::Particles: return rstd::format("particles={}", launch.particles);
            default: return String{};
            }
        }();
        rstd::io::println("canvas {} extent={}x{} items={} batches={} instance_bytes={} surface_culled={} clip_culled={}",
            workload, extent.width, extent.height, draws->items, draws->batches, draws->instance_bytes,
            draws->surface_culled, draws->clip_culled);
        rstd::io::println("canvas scissored_batches={} scissor_updates={}", draws->scissored_batches, draws->scissor_updates);
        rstd::io::println("canvas clip_elided_items={}", draws->clip_elided_items);
        if (paint.calls)
            rstd::io::println("canvas paint_samples={} paint_ms_avg={:.3}", paint.calls,
                double(paint.nanoseconds) / (1e6 * double(paint.calls)));
        if (timed) {
            const auto divisor = 1e6 * double(timed);
            rstd::io::println("canvas render_samples={} prepare_ms_avg={:.3} resolve_ms_avg={:.3} visibility_ms_avg={:.3} record_ms_avg={:.3}",
                timed, double(prepare.nanoseconds) / divisor, double(resolve.nanoseconds) / divisor,
                double(visibility.nanoseconds) / divisor, double(record.nanoseconds) / divisor);
        }
        if (gpu_samples)
            rstd::io::println("canvas gpu_samples={} gpu_ms_avg={:.3}", gpu_samples, gpu_nanoseconds / (1e6 * double(gpu_samples)));
    }
};
} // namespace

int main(int argc, char **argv) {
    unsigned limit{};
    Option<Gallery::CanvasLaunch> canvas;
    bool clip_elision{}, diagnostics{}, client_decoration{};
    Page initial_page = Page::Controls;
    if (!parse_args(argc, argv, canvas, limit, clip_elision, diagnostics, client_decoration, initial_page)) return 2;
    examples::Application app;
    const auto decoration = client_decoration ? host::WindowDecoration::Client : host::WindowDecoration::System;
    if (!app.open({.title = "vui gallery", .width = 800, .height = 600, .validation = canvas.is_none(),
                   .draw = {.timings = true, .clip_elision = clip_elision}, .decoration = decoration,
                   .diagnostics = diagnostics}))
        return 1;
    auto &ui = app.session.document();
    if (host::install_system_text(ui).is_err()) return 1;
    state::Graph window_state;
    host::WindowCaption caption(app.native(), window_state, decoration);
    Gallery gallery(app.session, canvas, initial_page);
    Option<cx::Element> bar;
    if (client_decoration) bar = Some(caption_view(cx::borrow(caption)));
    if (gallery.mount(rstd::move(bar)).is_err()) return 1;
    Serial animation_samples{}, animation_completions{};
    Scalar opacity_min{1}, opacity_max{};
    gpu::TextCacheStats cache; gpu::ImageCacheStats images;
    CanvasProfile profile;
    Serial surface_generation{};
    auto result = app.run(limit, [&](const SurfaceInfo &surface) {
        const auto size = surface.logical_size;
        const auto content = client_decoration ? caption.update(size, caption_height) : size;
        surface_generation = surface.generation;
        gallery.resize(size, {0, size.height - content.height, content.width, content.height}).unwrap();
    }, [&](const AdvanceResult &update) -> Result<empty, UiError> {
        if (client_decoration && caption.publish(surface_generation, gallery.popup_open()).is_err())
            return Err(UiError::InvalidValue);
        for (const auto &event : ui.poll_animation_events())
            if (event.reason == AnimationEndReason::Finished) ++animation_completions;
        auto node = gallery.picture();
        if (node.is_ok()) {
            auto opacity = ui.resolved_style(node.unwrap()).unwrap().opacity;
            opacity_min = rstd::min(opacity_min, opacity); opacity_max = rstd::cmp::max(opacity_max, opacity);
        }
        if (update.animations_active) ++animation_samples;
        return gallery.status();
    }, [&] {
        auto snapshot = app.snapshot();
        cache = snapshot.text;
        images = snapshot.images;
        if (canvas) profile.observe(snapshot);
    }, canvas.is_none());
    if (canvas) profile.report(*canvas, gallery.canvas_paint_time());
    rstd::io::println("animation samples={} completions={} opacity={:.3}..{:.3}", animation_samples, animation_completions, opacity_min, opacity_max);
    rstd::io::println("image uploads={} hits={} entries={}", images.uploads, images.hits, images.entries);
    rstd::io::println("glyph rasterizations={} uploads={} hits={} pages={}", cache.rasterizations, cache.uploads, cache.hits, cache.pages);
    return result;
}
