export module vui.examples.gallery:canvas_workload;
import :canvas_animation;
import :canvas_cube;
import :canvas_effect;
import :canvas_fourier;
import :canvas_gradient;
import :canvas_painting;
import :canvas_recording;
import :canvas_svg;
import :style;
import :parts;
import vui.compose;
import vui.examples;
import rstd;

namespace examples::gallery::detail {
constexpr Index canvas_loads[]{256, 1024, 4096};
enum class CanvasScene { Particles, Fourier, Cube, Animation, Gradient, Painting, Svg, Spirv };

struct CanvasOptions {
    Index particles{canvas_loads[1]};
    bool particles_playing{true};
    CanvasScene scene{CanvasScene::Particles};
    FourierOptions epicycles;
    CubeOptions cube;
    CanvasAnimationOptions animation;
    CanvasGradientOptions gradient;
    CanvasPaintingOptions painting;
    CanvasSvgOptions svg;
    friend auto operator==(CanvasOptions, CanvasOptions) -> bool = default;
};

namespace {
struct CanvasLayout {
    static constexpr Scalar button_height = 44;
    static constexpr Scalar toolbar_gap = 6;
    static constexpr Scalar scene_gap = 12;

    auto measure(LayoutMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        const auto width = limits.max_width.unwrap_or(440);
        const auto height = limits.max_height.unwrap_or(360);
        auto toolbar = context.measure_child(usize(0), {Some(Scalar(width)), Some(Scalar(height))});
        if (toolbar.is_err()) return Err(toolbar.unwrap_err());
        const auto top = rstd::min(height, toolbar->height + scene_gap);
        auto scene = context.measure_child(usize(1), {Some(Scalar(width)), Some(height - top)});
        if (scene.is_err()) return Err(scene.unwrap_err());
        return Ok(Size{width, height});
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        auto toolbar = context.desired_child(usize(0));
        if (toolbar.is_err()) return Err(toolbar.unwrap_err());
        const auto toolbar_height = rstd::min(size.height, toolbar->height);
        auto placed = context.arrange_child(usize(0), {0, 0, size.width, toolbar_height});
        if (placed.is_err()) return placed;
        const auto top = rstd::min(size.height, toolbar_height + scene_gap);
        return context.arrange_child(usize(1), {0, top, size.width, size.height - top});
    }
};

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
    for (Index i{}; i < count; ++i) {
        particles.push({2 * unit(), 2 * unit(), .12 + .29 * unit(), .14 + .34 * unit(),
                        8 + 24 * unit(), 6 + 16 * unit(), 6.28 * unit(), 3 * unit() - 1.5});
    }
    return particles;
}

auto bounce(Scalar position, Scalar span, Scalar margin) -> Scalar {
    const auto phase = position - 2 * __builtin_floor(position / 2);
    return rstd::min(phase, 2 - phase) * (span + 2 * margin) - margin;
}

auto outline(Index index, Rect bounds) -> Shape {
    switch (index % 4) {
    case 0: return Shape::circle({}, bounds.height / 2);
    case 1: return Shape::rounded_rect(bounds, {5, 2, 0, 7});
    case 2: return Shape::ellipse(bounds);
    default: return Shape::rectangle(bounds);
    }
}

struct CanvasPainter {
    struct State {
        Index count;
        bool playing;
        cx::Borrowed<CanvasRecording> recording;
        Vec<Particle> particles;
        ImageData sprite{examples::make_sample_image()};
        UiDocument *document{};
        UiId node;
        Option<MotionId> driver;
        Serial step{};

        auto sample(MotionContext &clock, FrameTiming) -> Result<MotionStatus, MotionError> {
            if (!playing) return Ok(MotionStatus::Idle);
            ++step;
            if (document->invalidate_paint(node).is_err()) return Err(MotionError::Unavailable);
            auto scheduled = clock.request_tick(clock.now_ns() + 16'666'667);
            if (scheduled.is_err()) return Err(scheduled.unwrap_err());
            return Ok(MotionStatus::Running);
        }

        auto draw(ModifierDrawContext &modifier) -> Result<empty, UiError> {
            auto &paint = modifier.paint();
            auto &canvas = paint.canvas();
            const auto size = paint.size();
            if (size.width <= 0 || size.height <= 0) return Ok(empty{});
            auto timer = recording->measure();
            const auto stage = Shape::rounded_rect({0, 0, size.width, size.height}, panel_radius);
            canvas.fill(stage, {0.009f, 0.016f, 0.023f, 1});
            canvas.save();
            canvas.clip(stage);
            const auto time = Scalar(step) / 60;
            constexpr Color accents[]{
                {.036f, .27f, .23f, .42f}, {.17f, .08f, .30f, .42f},
                {.32f, .091f, .057f, .42f}, {.23f, .22f, .095f, .42f},
                {.054f, .16f, .32f, .42f},
            };
            for (Index i{}; i < count; ++i) {
                const auto &particle = particles[usize(i)];
                const auto angle = particle.angle + particle.spin * time;
                const auto c = __builtin_cos(angle);
                const auto s = __builtin_sin(angle);
                const auto x = bounce(particle.x + particle.vx * time, size.width, particle.width / 2);
                const auto y = bounce(particle.y + particle.vy * time, size.height, particle.height / 2);
                const Rect body{-particle.width / 2, -particle.height / 2, particle.width, particle.height};
                canvas.save();
                canvas.transform({c, s, -s, c, x, y});
                if (i % 16 == 0) canvas.clip(Shape::ellipse(body));
                if (i % 32 == 0) {
                    canvas.image(sprite, body, {0, 0, Scalar(sprite.width()), Scalar(sprite.height())},
                                 ImageSampling::Linear, white(.72f));
                } else {
                    const auto shape = outline(i, body);
                    const auto ink = accents[i % 5];
                    canvas.fill(shape, ink.modulate(white(.57f)));
                    if (i % 8 < 4) canvas.border(shape, 1.25, ink);
                }
                canvas.restore();
            }
            canvas.restore();
            canvas.border(stage, 1, white(.14f));
            return Ok(empty{});
        }
    };

    Index count;
    bool playing;
    cx::Borrowed<CanvasRecording> recording;

    auto create() const -> State { return {count, playing, recording, make_particles(count)}; }

    auto update(State &state, cx::BehaviorContext &context) const -> cx::ComposeResult<empty> {
        const auto resume = playing && !state.playing;
        if (state.count != count) state.particles = make_particles(count);
        state.count = count;
        state.playing = playing;
        if (resume && state.driver.is_some() && context.session().motion().request(*state.driver).is_err())
            return Err(cx::ComposeError(cx::ComposeStage::Effect, Some(UiError::InvalidValue)));
        return Ok(empty{});
    }

    auto attach(State &state, cx::BehaviorContext &context, rstd::rc::Weak<State> receiver) const
        -> cx::ComposeResult<cx::EffectLease> {
        state.document = &context.document();
        state.node = context.target();
        auto registered = context.session().motion().bind(rstd::move(receiver));
        if (registered.is_err()) return Err(cx::ComposeError(cx::ComposeStage::Effect, Some(UiError::InvalidValue)));
        auto driver = registered.unwrap();
        state.driver = Some(MotionId(driver.id));
        return Ok(cx::EffectLease([binding = rstd::move(driver.binding)]() mutable { binding.disconnect(); }));
    }
};

auto workload_button(ref<str> title, Scalar width, bool active, auto action) -> cx::Element {
    return control_finish(cx::button(button_label(title), rstd::move(action), button_style(active))
        .style(NodeStyleBuilder{}.width(width).height(CanvasLayout::button_height).build()), active);
}
} // namespace

[[vui::compose]]
auto canvas_workload(cx::Borrowed<state::Cell<CanvasOptions>> settings, cx::Borrowed<CanvasRecording> recording,
                     Scalar width) -> cx::Element {
    auto read = cx::read(settings->value());
    const auto options = read.value();
    constexpr auto gap = CanvasLayout::toolbar_gap;
    const auto compact = width < 610;
    const auto columns = compact ? 4 : 8;
    const auto selector_width = rstd::min(Scalar(680), width);
    const auto scene_width = rstd::cmp::max(Scalar(0), (selector_width - (columns - 1) * gap) / columns);
    auto button_width = [width](unsigned count) {
        return rstd::cmp::max(Scalar(0), rstd::min(Scalar(84), (width - (count - 1) * gap) / count));
    };
    auto apply = [settings](auto update) {
        auto updated = state::read(settings->value()).unwrap().value();
        update(updated);
        settings->set(updated).unwrap();
    };
    auto change = [&](ref<str> title, Scalar extent, bool selected, auto update) {
        return workload_button(title, extent, selected, [apply, update] { apply(update); });
    };
    auto select = [&](ref<str> title, CanvasScene scene) {
        return change(title, scene_width, options.scene == scene, [scene](auto &value) { value.scene = scene; });
    };
    auto particles = select("Particles"_str, CanvasScene::Particles);
    auto fourier = select("Fourier"_str, CanvasScene::Fourier);
    auto cube = select("Cube"_str, CanvasScene::Cube);
    auto animation = select("Animation"_str, CanvasScene::Animation);
    auto gradient = select("Gradient"_str, CanvasScene::Gradient);
    auto painting = select("Painting"_str, CanvasScene::Painting);
    auto svg = select("SVG"_str, CanvasScene::Svg);
    auto spirv = select("SPIR-V"_str, CanvasScene::Spirv);
    auto selector = compact
        ? cx::Column{
            cx::Row{rstd::move(particles), rstd::move(fourier), rstd::move(cube), rstd::move(animation)}.gap(gap),
            cx::Row{rstd::move(gradient), rstd::move(painting), rstd::move(svg), rstd::move(spirv)}.gap(gap),
          }.gap(gap)
        : cx::Row{rstd::move(particles), rstd::move(fourier), rstd::move(cube),
                   rstd::move(animation), rstd::move(gradient), rstd::move(painting), rstd::move(svg),
                   rstd::move(spirv)}.gap(gap);
    auto playback = [&](bool playing, Scalar width, auto toggle) {
        return change(playing ? "Pause"_str : "Run"_str, width, false, toggle);
    };

    cx::Element controls, scene;
    switch (options.scene) {
    case CanvasScene::Particles: {
        const auto width = button_width(4);
        auto load = [&](ref<str> title, Index count) {
            return change(title, width, options.particles == count, [count](auto &value) { value.particles = count; });
        };
        controls = cx::Row{
            load("256"_str, canvas_loads[0]), load("1024"_str, canvas_loads[1]), load("4096"_str, canvas_loads[2]),
            playback(options.particles_playing, width, [](auto &value) {
                value.particles_playing = !value.particles_playing;
            })}.gap(gap);
        scene = cx::native(LayoutKind::Leaf).style(fill().hit_test_visible(false).build())
            .behavior(cx::Key{"canvas-particles"_str}, CanvasPainter{options.particles, options.particles_playing, recording});
        break;
    }
    case CanvasScene::Fourier: {
        const auto width = button_width(5);
        auto harmonics = [&](ref<str> title, Index count) {
            return change(title, width, options.epicycles.circles == count, [count](auto &value) {
                value.epicycles.circles = count;
            });
        };
        controls = cx::Row{
            harmonics("16"_str, fourier_counts[0]), harmonics("48"_str, fourier_counts[1]),
            harmonics("96"_str, fourier_counts[2]),
            playback(options.epicycles.playing, width,
                     [](auto &value) { value.epicycles.playing = !value.epicycles.playing; }),
            change("Reset"_str, width, false, [](auto &value) {
                ++value.epicycles.preset_revision;
            })}.gap(gap);
        scene = fourier_canvas(options.epicycles, recording);
        break;
    }
    case CanvasScene::Cube: {
        const auto width = button_width(3);
        controls =
            cx::Row{
                playback(options.cube.playing, width, [](auto &value) { value.cube.playing = !value.cube.playing; }),
                change("Scramble"_str, width, false,
                       [](auto &value) {
                           ++value.cube.scramble;
                           value.cube.playing = true;
                       }),
                change("Reset"_str, width, false,
                       [](auto &value) {
                           ++value.cube.reset;
                           value.cube.playing = false;
                       }),
            }
                .gap(gap);
        scene = cube_canvas(options.cube, recording);
        break;
    }
    case CanvasScene::Animation: {
        const auto button = rstd::min(Scalar(84), rstd::cmp::max(Scalar(0), width * .22));
        const auto damping = rstd::format("Damping {:.0f}", options.animation.damping);
        constexpr Scalar label_width = 82;
        const auto track = rstd::min(Scalar(156), rstd::cmp::max(Scalar(0), width - 2 * button - label_width - 3 * gap));
        controls =
            cx::Row{
                change("Move"_str, button, false,
                       [](auto &value) { value.animation.target = (value.animation.target + 1) % 3; }),
                playback(options.animation.playing, button,
                         [](auto &value) { value.animation.playing = !value.animation.playing; }),
                label(damping, 13, muted).style(label_style().width(label_width).build()),
                damping_slider(
                    options.animation.damping,
                    [apply](Scalar damping) { apply([damping](auto &value) { value.animation.damping = damping; }); })
                    .style(NodeStyleBuilder{}.width(track).height(CanvasLayout::button_height).build()),
            }
                .gap(gap);
        scene = animation_canvas(options.animation);
        break;
    }
    case CanvasScene::Gradient: {
        const auto button = button_width(3);
        controls =
            cx::Row{
                change("sRGB"_str, button, !options.gradient.perceptual,
                       [](auto &value) { value.gradient.perceptual = false; }),
                change("Oklab"_str, button, options.gradient.perceptual,
                       [](auto &value) { value.gradient.perceptual = true; }),
                change("Rotate 45°"_str, button, false,
                       [](auto &value) { value.gradient.turns = (value.gradient.turns + 1) % 8; }),
            }
                .gap(gap);
        scene = gradient_canvas(options.gradient);
        break;
    }
    case CanvasScene::Painting: {
        const auto button = button_width(5);
        constexpr ref<str> brush_names[painting_brush_count]{"Brush S"_str, "Brush M"_str, "Brush L"_str};
        auto actions = cx::elements({
            change("Solid"_str, button, !options.painting.dashed, [](auto &value) { value.painting.dashed = false; }),
            change("Dashed"_str, button, options.painting.dashed, [](auto &value) { value.painting.dashed = true; }),
            change(brush_names[options.painting.brush], button, false, [](auto &value) {
                value.painting.brush = (value.painting.brush + 1) % painting_brush_count;
            }),
            change("Undo"_str, button, false, [](auto &value) { ++value.painting.undo; }),
            change("Clear"_str, button, false, [](auto &value) { ++value.painting.clear; }),
        });
        if (width >= 560) actions.push(label("Shift locks axis"_str, 13, muted));
        controls = cx::Row{rstd::move(actions)}.gap(gap);
        scene = painting_canvas(options.painting);
        break;
    }
    case CanvasScene::Svg: {
        const Index columns = width >= 460 ? 5 : width >= 340 ? 4 : 3;
        const auto button = button_width(columns);
        auto sample = [&](ref<str> title, SvgSample value) {
            return change(title, button, options.svg.sample == value, [value](auto &state) { state.svg.sample = value; });
        };
        auto actions = cx::elements({
            sample("Fill"_str, SvgSample::Fill), sample("Caps"_str, SvgSample::Caps), sample("Joins"_str, SvgSample::Joins),
            sample("Gradients"_str, SvgSample::Gradients), sample("Use"_str, SvgSample::Use), sample("Clips"_str, SvgSample::Clips),
            sample("Composite"_str, SvgSample::Composite), sample("Stroke"_str, SvgSample::Stroke),
            sample("Effects"_str, SvgSample::Effects),
            change("Accent"_str, button, options.svg.alternate_ink, [](auto &state) {
                state.svg.alternate_ink = !state.svg.alternate_ink;
            }),
        });
        auto rows = cx::elements({});
        for (usize index{}; index < actions.len();) {
            auto cells = cx::elements({});
            for (Index column{}; column < columns && index < actions.len(); ++column, ++index)
                cells.push(rstd::move(actions[index]));
            rows.push(cx::Row{rstd::move(cells)}.gap(gap));
        }
        auto row = cx::Column{rstd::move(rows)}.gap(gap);
        if (options.svg.sample == SvgSample::Caps)
            controls = cx::Column{rstd::move(row), label("Butt   ·   Round   ·   Square"_str, 13, muted)}.gap(gap);
        else if (options.svg.sample == SvgSample::Joins)
            controls = cx::Column{rstd::move(row), label("Miter   ·   Round   ·   Bevel"_str, 13, muted)}.gap(gap);
        else
            controls = rstd::move(row);
        scene = svg_canvas(options.svg);
        break;
    }
    case CanvasScene::Spirv:
        scene = effect_canvas(width);
        break;
    }
    auto toolbar = options.scene == CanvasScene::Spirv
        ? cx::Column{rstd::move(selector)}
        : cx::Column{rstd::move(selector), rstd::move(controls)}.gap(gap);
    return layout_part(CanvasLayout{}, cx::elements({rstd::move(toolbar), rstd::move(scene)}))
        .style(fill().hit_self(false).build());
}
} // namespace examples::gallery::detail
