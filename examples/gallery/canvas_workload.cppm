export module vui.examples.gallery:canvas_workload;
import :canvas_animation;
import :canvas_cube;
import :canvas_effect;
import :canvas_fourier;
import :canvas_gradient;
import :canvas_painting;
import :canvas_recording;
import :canvas_svg;
import :choices;
import :style;

import vui.compose;
import vui.examples;
import rstd;

namespace examples::gallery::detail {
constexpr Index canvas_loads[] { 256, 1024, 4096 };
enum class CanvasScene { Particles,
                         Fourier,
                         Cube,
                         Animation,
                         Gradient,
                         Painting,
                         Svg,
                         Spirv };

struct CanvasOptions {
    Index particles { canvas_loads[1] };
    bool particles_playing { true };
    CanvasScene scene { CanvasScene::Particles };
    FourierOptions epicycles;
    CubeOptions cube;
    CanvasAnimationOptions animation;
    CanvasGradientOptions gradient;
    CanvasPaintingOptions painting;
    CanvasSvgOptions svg;
    friend auto operator==(CanvasOptions, CanvasOptions) -> bool = default;
};

namespace {
struct Particle {
    Scalar x, y, vx, vy, width, height, angle, spin;
};

auto make_particles(Index count) -> Vec<Particle> {
    Vec<Particle> particles;
    particles.reserve(usize(count));
    Index seed = 0x47de530bu;
    auto unit = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return Scalar(seed >> 8) / 0x1p24;
    };
    for (Index i {}; i < count; ++i) {
        particles.push({ 2 * unit(), 2 * unit(), .12 + .29 * unit(), .14 + .34 * unit(), 8 + 24 * unit(), 6 + 16 * unit(), 6.28 * unit(), 3 * unit() - 1.5 });
    }
    return particles;
}

auto bounce(Scalar position, Scalar span, Scalar margin) -> Scalar {
    const auto phase = position - 2 * rstd::f64(position / 2).floor().to_primitive();
    return rstd::min(phase, 2 - phase) * (span + 2 * margin) - margin;
}

auto outline(Index index, Rect bounds) -> Shape {
    switch (index % 4) {
    case 0:
        return Shape::circle({}, bounds.height / 2);
    case 1:
        return Shape::rounded_rect(bounds, { 5, 2, 0, 7 });
    case 2:
        return Shape::ellipse(bounds);
    default:
        return Shape::rectangle(bounds);
    }
}

struct CanvasPainter {
    struct Node {
        Index count;
        bool playing;
        cx::Borrowed<CanvasRecording> recording;
        Vec<Particle> particles;
        ImageData sprite { examples::make_sample_image() };
        UiId node;
        Option<MotionId> driver;
        CanvasPlayback playback;
        Serial elapsed_ns {};

        auto sample(MotionContext &clock, FrameTiming timing) -> Result<MotionStatus, MotionError> {
            if (!playing)
                return Ok(MotionStatus::Idle);
            elapsed_ns += playback.advance(timing);
            return paint_canvas_frame(clock, node);
        }

        auto draw(ModifierDrawContext &modifier) -> Result<empty, UiError> {
            auto &paint = modifier.paint();
            auto &canvas = paint.canvas();
            const auto size = paint.size();
            if (size.width <= 0 || size.height <= 0)
                return Ok(empty {});
            auto timer = recording->measure();
            const auto stage = Shape::rounded_rect({ 0, 0, size.width, size.height }, panel_radius);
            canvas.fill(stage, { 0.009f, 0.016f, 0.023f, 1 });
            canvas.save();
            canvas.clip(stage);
            const auto time = Scalar(elapsed_ns) / 1e9;
            constexpr Color accents[] {
                { .036f, .27f, .23f, .42f },
                { .17f, .08f, .30f, .42f },
                { .32f, .091f, .057f, .42f },
                { .23f, .22f, .095f, .42f },
                { .054f, .16f, .32f, .42f },
            };
            for (Index i {}; i < count; ++i) {
                const auto &particle = particles[usize(i)];
                const auto angle = particle.angle + particle.spin * time;
                const auto c = rstd::f64(angle).cos().to_primitive();
                const auto s = rstd::f64(angle).sin().to_primitive();
                const auto x = bounce(particle.x + particle.vx * time, size.width, particle.width / 2);
                const auto y = bounce(particle.y + particle.vy * time, size.height, particle.height / 2);
                const Rect body { -particle.width / 2, -particle.height / 2, particle.width, particle.height };
                canvas.save();
                canvas.transform({ c, s, -s, c, x, y });
                if (i % 16 == 0)
                    canvas.clip(Shape::ellipse(body));
                if (i % 32 == 0) {
                    canvas.image(sprite, body, { 0, 0, Scalar(sprite.width()), Scalar(sprite.height()) }, ImageSampling::Linear, white(.72f));
                } else {
                    const auto shape = outline(i, body);
                    const auto ink = accents[i % 5];
                    canvas.fill(shape, ink.modulate(white(.57f)));
                    if (i % 8 < 4)
                        canvas.border(shape, 1.25, ink);
                }
                canvas.restore();
            }
            canvas.restore();
            canvas.border(stage, 1, white(.14f));
            return Ok(empty {});
        }

        auto attach(cx::BehaviorContext &context, rstd::rc::Weak<Node> receiver)
            -> cx::ComposeResult<cx::EffectLease> {
            node = context.target();
            auto registered = context.session().motion().bind(rstd::move(receiver));
            if (registered.is_err())
                return Err(cx::ComposeError(cx::ComposeStage::Effect, Some(UiError::InvalidValue)));
            auto registration = registered.unwrap();
            driver = Some(MotionId(registration.id));
            return Ok(cx::EffectLease([binding = rstd::move(registration.binding)]() mutable {
                binding.disconnect();
            }));
        }
    };

    Index count;
    bool playing;
    cx::Borrowed<CanvasRecording> recording;

    auto create() const -> cx::ComposeResult<Node> {
        return Ok(Node { count, playing, recording, make_particles(count) });
    }

    auto update(Node &state, cx::BehaviorContext &context) const -> cx::ComposeResult<empty> {
        const auto resume = playing && !state.playing;
        if (resume && state.driver.is_some() && context.session().motion().request(*state.driver).is_err())
            return Err(cx::ComposeError(cx::ComposeStage::Effect, Some(UiError::InvalidValue)));
        if (resume)
            state.playback.pause();
        if (state.count != count)
            state.particles = make_particles(count);
        state.count = count;
        state.playing = playing;
        return Ok(empty {});
    }
};

auto workload_button(ref<str> title, auto action, bool primary = false) -> cx::Element {
    auto content = button_label(title, primary ? on_accent : foreground).modifier(cx::Modifier {}.padding(Insets { 15, 0, 15, 0 }));
    return finished_button(rstd::move(content), rstd::move(action), primary ? primary_style() : button_style())
        .modifier(cx::Modifier {}.height(36));
}

template <class Value>
struct CanvasChoice {
    ref<str> label;
    Value value;
};

constexpr CanvasChoice<CanvasScene> canvas_scenes[] {
    { "Particles"_str, CanvasScene::Particles },
    { "Fourier"_str, CanvasScene::Fourier },
    { "Cube"_str, CanvasScene::Cube },
    { "Animation"_str, CanvasScene::Animation },
    { "Gradient"_str, CanvasScene::Gradient },
    { "Painting"_str, CanvasScene::Painting },
    { "SVG"_str, CanvasScene::Svg },
#if LITO_FEAT_WEBGPU
    { "WGSL"_str, CanvasScene::Spirv },
#else
    { "SPIR-V"_str, CanvasScene::Spirv },
#endif
};
constexpr CanvasChoice<SvgSample> svg_samples[] {
    { "Fill"_str, SvgSample::Fill },
    { "Caps"_str, SvgSample::Caps },
    { "Joins"_str, SvgSample::Joins },
    { "Gradients"_str, SvgSample::Gradients },
    { "Use"_str, SvgSample::Use },
    { "Clips"_str, SvgSample::Clips },
    { "Composite"_str, SvgSample::Composite },
    { "Stroke"_str, SvgSample::Stroke },
    { "Effects"_str, SvgSample::Effects },
};
constexpr CanvasChoice<Index> particle_counts[] {
    { "256"_str, canvas_loads[0] },
    { "1024"_str, canvas_loads[1] },
    { "4096"_str, canvas_loads[2] },
};
constexpr CanvasChoice<Index> harmonic_counts[] {
    { "16"_str, fourier_counts[0] },
    { "48"_str, fourier_counts[1] },
    { "96"_str, fourier_counts[2] },
};
constexpr CanvasChoice<Index> brush_sizes[painting_brush_count] {
    { "Small"_str, 0 },
    { "Medium"_str, 1 },
    { "Large"_str, 2 },
};
constexpr CanvasChoice<bool> line_styles[] { { "Solid"_str, false }, { "Dashed"_str, true } };
constexpr CanvasChoice<bool> color_spaces[] { { "sRGB"_str, false }, { "Oklab"_str, true } };

template <class Value, auto Count>
auto canvas_menu(ref<str> title, const CanvasChoice<Value> (&choices)[Count], Value selected, auto choose, bool compact = false)
    -> cx::Element {
    Vec<ChoiceItem> items;
    items.reserve(usize(Count));
    auto current = choices[0].label;
    for (const auto &choice : choices) {
        const auto matches = choice.value == selected;
        if (matches)
            current = choice.label;
        items.push(ChoiceItem { .label = choice.label,
                                .action = [choose, value = choice.value] {
                                    choose(value);
                                },
                                .selected = matches });
    }
    return select_menu(title, current, rstd::move(items), compact);
}
} // namespace

auto canvas_title(const CanvasOptions &options) -> String {
    for (const auto &scene : canvas_scenes) {
        if (scene.value != options.scene)
            continue;
        if (options.scene == CanvasScene::Svg)
            for (const auto &sample : svg_samples)
                if (sample.value == options.svg.sample)
                    return rstd::format("{} · {}", scene.label, sample.label);
        return String::make(scene.label);
    }
    return {};
}

[[vui::compose]]
auto scene_selector(cx::Borrowed<state::Cell<CanvasOptions>> settings, Scalar width) -> cx::Element {
    auto scene = cx::read(settings->value()).scene;
    auto selector = canvas_menu("Scene"_str, canvas_scenes, scene, [settings](CanvasScene next) {
        auto value = state::read(settings->value()).unwrap().value();
        value.scene = next;
        settings->set(value).unwrap();
    },
                                true);
    if (width < 450)
        return selector;
    return cx::row({ .gap = 12, .align = cx::Align::Center }, { label("Scene"_str, 13, muted), rstd::move(selector) });
}

[[vui::compose]]
auto canvas_workload(cx::Borrowed<state::Cell<CanvasOptions>> settings, cx::Borrowed<CanvasRecording> recording,
                     PageLayout page) -> cx::Element {
    const auto width = page.width;
    const auto options = cx::read(settings->value());
    auto apply = [settings](auto update) {
        auto updated = state::read(settings->value()).unwrap().value();
        update(updated);
        settings->set(updated).unwrap();
    };
    auto action = [apply](ref<str> title, auto update, bool primary = false) {
        return workload_button(title, [apply, update] {
            apply(update);
        },
                               primary);
    };
    auto playback = [action](bool playing, auto toggle) {
        return action(playing ? "Pause"_str : "Play"_str, toggle, true);
    };
    Vec<cx::Element> toolbar_items;
    cx::Element scene;
    ref<str> legend = ""_str;
    switch (options.scene) {
    case CanvasScene::Particles: {
        auto count = canvas_menu("Count"_str, particle_counts, options.particles, [apply](Index count) {
            apply([count](auto &value) {
                value.particles = count;
            });
        });
        toolbar_items.push(rstd::move(count));
        toolbar_items.push(playback(options.particles_playing, [](auto &value) {
            value.particles_playing = !value.particles_playing;
        }));
        scene = cx::native(LayoutKind::Leaf).hit_test_visible(false).modifier(fill_size()).behavior(CanvasPainter { options.particles, options.particles_playing, recording });
        break;
    }
    case CanvasScene::Fourier: {
        toolbar_items.push(label("Harmonics"_str));
        for (auto choice : harmonic_counts) {
            const auto active = options.epicycles.circles == choice.value;
            toolbar_items.push(finished_button(button_label(choice.label, active ? accent : foreground), [apply, count = choice.value] {
                                   apply([count](auto &value) {
                                       value.epicycles.circles = count;
                                   });
                               },
                                               button_style(active),
                                               false)
                                   .modifier(cx::Modifier {}.size(48, 36)));
        }
        toolbar_items.push(action("Reset"_str, [](auto &value) {
            ++value.epicycles.preset_revision;
        }));
        toolbar_items.push(playback(options.epicycles.playing, [](auto &value) {
            value.epicycles.playing = !value.epicycles.playing;
        }));
        scene = fourier_canvas(options.epicycles, recording);
        break;
    }
    case CanvasScene::Cube: {
        toolbar_items.push(action("Scramble"_str, [](auto &value) {
            ++value.cube.scramble;
            value.cube.playing = true;
        }));
        toolbar_items.push(action("Reset"_str, [](auto &value) {
            ++value.cube.reset;
            value.cube.playing = false;
        }));
        toolbar_items.push(playback(options.cube.playing, [](auto &value) {
            value.cube.playing = !value.cube.playing;
        }));
        scene = cube_canvas(options.cube, recording);
        break;
    }
    case CanvasScene::Animation: {
        toolbar_items.push(action("Move"_str, [](auto &value) {
            value.animation.target = (value.animation.target + 1) % 3;
        }));
        toolbar_items.push(playback(options.animation.playing, [](auto &value) {
            value.animation.playing = !value.animation.playing;
        }));
        const auto damping = rstd::format("Damping {:.0f}", options.animation.damping);
        toolbar_items.push(label(damping, 13, muted));
        toolbar_items.push(damping_slider(options.animation.damping, [apply](Scalar damping) {
                               apply([damping](auto &value) {
                                   value.animation.damping = damping;
                               });
                           }).modifier(cx::Modifier {}.size(156, 36)));
        scene = animation_canvas(options.animation);
        break;
    }
    case CanvasScene::Gradient: {
        toolbar_items.push(canvas_menu("Color space"_str, color_spaces, options.gradient.perceptual, [apply](bool perceptual) {
            apply([perceptual](auto &value) {
                value.gradient.perceptual = perceptual;
            });
        }));
        toolbar_items.push(action("Rotate 45°"_str, [](auto &value) {
            value.gradient.turns = (value.gradient.turns + 1) % 8;
        }));
        scene = gradient_canvas(options.gradient);
        break;
    }
    case CanvasScene::Painting: {
        toolbar_items.push(canvas_menu("Stroke"_str, line_styles, options.painting.dashed, [apply](bool dashed) {
            apply([dashed](auto &value) {
                value.painting.dashed = dashed;
            });
        }));
        toolbar_items.push(canvas_menu("Brush"_str, brush_sizes, options.painting.brush, [apply](Index size) {
            apply([size](auto &value) {
                value.painting.brush = size;
            });
        }));
        toolbar_items.push(action("Undo"_str, [](auto &value) {
            ++value.painting.undo;
        }));
        toolbar_items.push(action("Clear"_str, [](auto &value) {
            ++value.painting.clear;
        }));
        if (width >= 670)
            toolbar_items.push(label("Shift locks axis"_str, 13, muted));
        scene = painting_canvas(options.painting);
        break;
    }
    case CanvasScene::Svg: {
        auto sample = canvas_menu("Sample"_str, svg_samples, options.svg.sample, [apply](SvgSample sample) {
            apply([sample](auto &value) {
                value.svg.sample = sample;
            });
        });
        auto accent = toggle_control("Alternate accent"_str, options.svg.alternate_ink, SemanticsRole::Switch, [apply] {
            apply([](auto &value) {
                value.svg.alternate_ink = !value.svg.alternate_ink;
            });
        });
        toolbar_items.push(rstd::move(sample));
        toolbar_items.push(rstd::move(accent));
        if (options.svg.sample == SvgSample::Caps)
            legend = "Butt   ·   Round   ·   Square"_str;
        else if (options.svg.sample == SvgSample::Joins)
            legend = "Miter   ·   Round   ·   Bevel"_str;
        scene = svg_canvas(options.svg);
        break;
    }
    case CanvasScene::Spirv:
        scene = effect_canvas(width);
        break;
    }
    if (toolbar_items.is_empty())
        return rstd::move(scene).modifier(cx::Modifier {}.padding(page.content_padding));
    auto strip = cx::flow_row(rstd::move(toolbar_items), { .column_spacing = 10, .row_spacing = 8, .align = Alignment::Center });
    auto rows = cx::elements({ rstd::move(strip) });
    if (!legend->is_empty())
        rows.push(label(legend, 13, muted));
    auto toolbar = panel_column(rstd::move(rows), 8);
    return cx::column({ .modifier = fill_size().padding(page.content_padding), .gap = panel_gap, .hit_self = false },
                      { cx::column_item({ .weight = 1 }, rstd::move(scene)), rstd::move(toolbar) });
}
} // namespace examples::gallery::detail
