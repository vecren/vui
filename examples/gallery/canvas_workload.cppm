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
        auto toolbar = context.measure_child(usize(0), { Some(Scalar(width)), Some(Scalar(height)), width });
        if (toolbar.is_err()) return Err(toolbar.unwrap_err());
        const auto top = rstd::min(height, toolbar->height + scene_gap);
        auto scene = context.measure_child(usize(1), { Some(Scalar(width)), Some(height - top), width, height - top });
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

struct CanvasToolbarSlots {
    static constexpr Scalar column_gap = 12;
    Scalar width, x{}, y{}, row_height{};

    auto place(Size item) -> Rect {
        if (x > 0 && x + item.width > width) {
            y += row_height + CanvasLayout::toolbar_gap;
            x = 0;
            row_height = 0;
        }
        const auto height = rstd::cmp::max(item.height, CanvasLayout::button_height);
        const Rect slot { x, y + (height - item.height) / 2, item.width, item.height };
        x += item.width + column_gap;
        row_height = rstd::cmp::max(row_height, height);
        return slot;
    }
};

struct CanvasToolbarLayout {
    auto measure(LayoutMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        CanvasToolbarSlots slots{limits.max_width.unwrap_or(440)};
        for (usize i; i < context.child_count(); ++i) {
            auto item = context.measure_child(i, {Some(Scalar(slots.width)), limits.max_height});
            if (item.is_err())
                return Err(item.unwrap_err());
            slots.place(*item);
        }
        auto height = slots.y + slots.row_height;
        return Ok(Size{slots.width, rstd::min(height, limits.max_height.unwrap_or(height))});
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        CanvasToolbarSlots slots{size.width};
        for (usize i; i < context.child_count(); ++i) {
            auto item = context.desired_child(i);
            if (item.is_err())
                return Err(item.unwrap_err());
            const auto slot = slots.place(*item);
            auto result = context.arrange_child(i, slot);
            if (result.is_err())
                return result;
        }
        return Ok(empty{});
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
    const auto phase = position - 2 * rstd::f64(position / 2).floor().to_primitive();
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
    struct Node {
        Index count;
        bool playing;
        cx::Borrowed<CanvasRecording> recording;
        Vec<Particle> particles;
        ImageData sprite{examples::make_sample_image()};
        UiId node;
        Option<MotionId> driver;
        CanvasPlayback playback;
        Serial elapsed_ns{};

        auto sample(MotionContext &clock, FrameTiming timing) -> Result<MotionStatus, MotionError> {
            if (!playing) return Ok(MotionStatus::Idle);
            elapsed_ns += playback.advance(timing);
            return paint_canvas_frame(clock, node);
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
            const auto time = Scalar(elapsed_ns) / 1e9;
            constexpr Color accents[]{
                {.036f, .27f, .23f, .42f}, {.17f, .08f, .30f, .42f},
                {.32f, .091f, .057f, .42f}, {.23f, .22f, .095f, .42f},
                {.054f, .16f, .32f, .42f},
            };
            for (Index i{}; i < count; ++i) {
                const auto &particle = particles[usize(i)];
                const auto angle = particle.angle + particle.spin * time;
                const auto c = rstd::f64(angle).cos().to_primitive();
                const auto s = rstd::f64(angle).sin().to_primitive();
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

        auto attach(cx::BehaviorContext &context, rstd::rc::Weak<Node> receiver)
            -> cx::ComposeResult<cx::EffectLease> {
            node = context.target();
            auto registered = context.session().motion().bind(rstd::move(receiver));
            if (registered.is_err()) return Err(cx::ComposeError(cx::ComposeStage::Effect, Some(UiError::InvalidValue)));
            auto registration = registered.unwrap();
            driver = Some(MotionId(registration.id));
            return Ok(cx::EffectLease([binding = rstd::move(registration.binding)]() mutable { binding.disconnect(); }));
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
        if (resume) state.playback.pause();
        if (state.count != count) state.particles = make_particles(count);
        state.count = count;
        state.playing = playing;
        return Ok(empty {});
    }
};

auto workload_button(ref<str> title, Scalar width, auto action) -> cx::Element {
    return finished_button(button_label(title), rstd::move(action), button_style())
        .modifier(cx::Modifier {}.width(width).height(CanvasLayout::button_height));
}

template <class Value> struct CanvasChoice {
    ref<str> label;
    Value value;
};

constexpr CanvasChoice<CanvasScene> canvas_scenes[]{
    {"Particles"_str, CanvasScene::Particles},
    {"Fourier"_str, CanvasScene::Fourier},
    {"Cube"_str, CanvasScene::Cube},
    {"Animation"_str, CanvasScene::Animation},
    {"Gradient"_str, CanvasScene::Gradient},
    {"Painting"_str, CanvasScene::Painting},
    {"SVG"_str, CanvasScene::Svg},
#if LITO_FEAT_WEBGPU
    {"WGSL"_str, CanvasScene::Spirv},
#else
    {"SPIR-V"_str, CanvasScene::Spirv},
#endif
};
constexpr CanvasChoice<SvgSample> svg_samples[]{
    {"Fill"_str, SvgSample::Fill},           {"Caps"_str, SvgSample::Caps},     {"Joins"_str, SvgSample::Joins},
    {"Gradients"_str, SvgSample::Gradients}, {"Use"_str, SvgSample::Use},       {"Clips"_str, SvgSample::Clips},
    {"Composite"_str, SvgSample::Composite}, {"Stroke"_str, SvgSample::Stroke}, {"Effects"_str, SvgSample::Effects},
};
constexpr CanvasChoice<Index> particle_counts[]{
    {"256"_str, canvas_loads[0]},
    {"1024"_str, canvas_loads[1]},
    {"4096"_str, canvas_loads[2]},
};
constexpr CanvasChoice<Index> harmonic_counts[]{
    {"16"_str, fourier_counts[0]},
    {"48"_str, fourier_counts[1]},
    {"96"_str, fourier_counts[2]},
};
constexpr CanvasChoice<Index> brush_sizes[painting_brush_count]{
    {"Small"_str, 0},
    {"Medium"_str, 1},
    {"Large"_str, 2},
};
constexpr CanvasChoice<bool> line_styles[]{{"Solid"_str, false}, {"Dashed"_str, true}};
constexpr CanvasChoice<bool> color_spaces[]{{"sRGB"_str, false}, {"Oklab"_str, true}};

template <class Value, auto Count>
auto canvas_menu(ref<str> title, const CanvasChoice<Value> (&choices)[Count], Value selected, auto choose)
    -> cx::Element {
    Vec<ChoiceItem> items;
    items.reserve(usize(Count));
    auto current = choices[0].label;
    for (const auto &choice : choices) {
        const auto matches = choice.value == selected;
        if (matches)
            current = choice.label;
        items.push(ChoiceItem{.label = choice.label,
                              .action = [choose, value = choice.value] { choose(value); },
                              .selected = matches});
    }
    return select_menu(title, current, rstd::move(items));
}
} // namespace

auto canvas_title(const CanvasOptions &options) -> String {
    for (const auto &scene : canvas_scenes) {
        if (scene.value != options.scene) continue;
        if (options.scene == CanvasScene::Svg)
            for (const auto &sample : svg_samples)
                if (sample.value == options.svg.sample)
                    return rstd::format("{} · {}", scene.label, sample.label);
        return String::make(scene.label);
    }
    return {};
}

[[vui::compose]]
auto canvas_workload(cx::Borrowed<state::Cell<CanvasOptions>> settings, cx::Borrowed<CanvasRecording> recording,
                     Scalar width) -> cx::Element {
    const auto options = cx::read(settings->value());
    constexpr auto gap = CanvasLayout::toolbar_gap;
    constexpr auto group_gap = CanvasToolbarSlots::column_gap;
    constexpr Scalar paired_selects_width = 304;
    auto button_width = [width](unsigned count) {
        return rstd::cmp::max(Scalar(0), rstd::min(Scalar(84), (width - (count - 1) * gap) / count));
    };
    auto apply = [settings](auto update) {
        auto updated = state::read(settings->value()).unwrap().value();
        update(updated);
        settings->set(updated).unwrap();
    };
    auto action = [&](ref<str> title, Scalar extent, auto update) {
        return workload_button(title, extent, [apply, update] { apply(update); });
    };
    auto selector = canvas_menu("Scene"_str, canvas_scenes, options.scene,
                                [apply](CanvasScene scene) { apply([scene](auto &value) { value.scene = scene; }); });
    auto toolbar_items = cx::elements({rstd::move(selector)});
    auto playback = [&](bool playing, Scalar width, auto toggle) {
        return action(playing ? "Pause"_str : "Play"_str, width, toggle);
    };

    cx::Element controls, scene;
    ref<str> legend = ""_str;
    switch (options.scene) {
    case CanvasScene::Particles: {
        auto count = canvas_menu("Count"_str, particle_counts, options.particles,
                                 [apply](Index count) { apply([count](auto &value) { value.particles = count; }); });
        controls = cx::row({ .gap = gap }, { rstd::move(count), playback(options.particles_playing, button_width(4), [](auto &value) {
                                                 value.particles_playing = !value.particles_playing;
                                             }) });
        scene = cx::native(LayoutKind::Leaf).hit_test_visible(false).modifier(fill_size()).behavior(CanvasPainter { options.particles, options.particles_playing, recording });
        break;
    }
    case CanvasScene::Fourier: {
        const auto width = button_width(5);
        auto harmonics = canvas_menu("Harmonics"_str, harmonic_counts, options.epicycles.circles, [apply](Index count) {
            apply([count](auto &value) { value.epicycles.circles = count; });
        });
        controls = cx::row({ .gap = gap }, { rstd::move(harmonics), playback(options.epicycles.playing, width, [](auto &value) {
                                                 value.epicycles.playing = !value.epicycles.playing;
                                             }),
                                             action("Reset"_str, width, [](auto &value) {
                                                 ++value.epicycles.preset_revision;
                                             }) });
        scene = fourier_canvas(options.epicycles, recording);
        break;
    }
    case CanvasScene::Cube: {
        const auto width = button_width(3);
        controls =
            cx::row({ .gap = gap }, {
                                        playback(options.cube.playing, width, [](auto &value) {
                                            value.cube.playing = !value.cube.playing;
                                        }),
                                        action("Scramble"_str, width, [](auto &value) {
                                            ++value.cube.scramble;
                                            value.cube.playing = true;
                                        }),
                                        action("Reset"_str, width, [](auto &value) {
                                            ++value.cube.reset;
                                            value.cube.playing = false;
                                        }),
                                    });
        scene = cube_canvas(options.cube, recording);
        break;
    }
    case CanvasScene::Animation: {
        const auto button = rstd::min(Scalar(84), rstd::cmp::max(Scalar(0), width * .22));
        const auto damping = rstd::format("Damping {:.0f}", options.animation.damping);
        constexpr Scalar label_width = 82;
        const auto track = rstd::min(Scalar(156), rstd::cmp::max(Scalar(0), width - 2 * button - label_width - 3 * gap));
        controls =
            cx::row({ .gap = gap }, {
                                        action("Move"_str, button, [](auto &value) {
                                            value.animation.target = (value.animation.target + 1) % 3;
                                        }),
                                        playback(options.animation.playing, button, [](auto &value) {
                                            value.animation.playing = !value.animation.playing;
                                        }),
                                        label(damping, 13, muted).style(label_style().build()).modifier(cx::Modifier {}.width(label_width)),
                                        damping_slider(options.animation.damping, [apply](Scalar damping) {
                                            apply([damping](auto &value) {
                                                value.animation.damping = damping;
                                            });
                                        }).modifier(cx::Modifier {}.width(track).height(CanvasLayout::button_height)),
                                    });
        scene = animation_canvas(options.animation);
        break;
    }
    case CanvasScene::Gradient: {
        auto space =
            canvas_menu("Color space"_str, color_spaces, options.gradient.perceptual, [apply](bool perceptual) {
                apply([perceptual](auto &value) { value.gradient.perceptual = perceptual; });
            });
        controls = cx::row({ .gap = gap }, { rstd::move(space), action("Rotate 45°"_str, 96, [](auto &value) {
                                                 value.gradient.turns = (value.gradient.turns + 1) % 8;
                                             }) });
        scene = gradient_canvas(options.gradient);
        break;
    }
    case CanvasScene::Painting: {
        const auto button = button_width(5);
        auto stroke = canvas_menu("Stroke"_str, line_styles, options.painting.dashed, [apply](bool dashed) {
            apply([dashed](auto &value) { value.painting.dashed = dashed; });
        });
        auto brush = canvas_menu("Brush"_str, brush_sizes, options.painting.brush,
                                 [apply](Index size) { apply([size](auto &value) { value.painting.brush = size; }); });
        auto undo = action("Undo"_str, button, [](auto &value) { ++value.painting.undo; });
        auto clear = action("Clear"_str, button, [](auto &value) { ++value.painting.clear; });
        if (width >= 496) {
            auto items = cx::elements({rstd::move(stroke), rstd::move(brush), rstd::move(undo), rstd::move(clear)});
            if (width >= 620)
                items.push(label("Shift locks axis"_str, 13, muted));
            controls = cx::row({ .gap = group_gap }, rstd::move(items));
        } else if (width >= paired_selects_width) {
            auto items = cx::row({ .gap = group_gap }, { rstd::move(stroke), rstd::move(brush) });
            auto commands = cx::row({ .gap = gap }, { rstd::move(undo), rstd::move(clear) });
            controls = cx::column({ .gap = gap }, { rstd::move(items), rstd::move(commands) });
        } else {
            controls =
                cx::column({ .gap = gap }, {
                                               cx::row({ .gap = gap }, { rstd::move(stroke), rstd::move(undo) }),
                                               cx::row({ .gap = gap }, { rstd::move(brush), rstd::move(clear) }),
                                           });
        }
        scene = painting_canvas(options.painting);
        break;
    }
    case CanvasScene::Svg: {
        auto sample = canvas_menu("Sample"_str, svg_samples, options.svg.sample, [apply](SvgSample sample) {
            apply([sample](auto &value) { value.svg.sample = sample; });
        });
        auto accent = toggle_control("Alternate accent"_str, options.svg.alternate_ink, SemanticsRole::Switch,
                                     [apply] {
                                         apply([](auto &value) { value.svg.alternate_ink = !value.svg.alternate_ink; });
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
    if (options.scene != CanvasScene::Spirv && options.scene != CanvasScene::Svg)
        toolbar_items.push(rstd::move(controls));
    // Reflow the toolbar without unmounting a popup's focus target.
    auto strip = layout_part(CanvasToolbarLayout {}, rstd::move(toolbar_items))
                     .hit_self(false)
                     .modifier(cx::Modifier {}.width(cx::Fill));
    auto toolbar_rows = cx::elements({rstd::move(strip)});
    if (!legend->is_empty())
        toolbar_rows.push(label(legend, 13, muted));
    auto toolbar = cx::column({ .gap = gap }, rstd::move(toolbar_rows));
    return layout_part(CanvasLayout {}, cx::elements({ rstd::move(toolbar), rstd::move(scene) }))
        .hit_self(false)
        .modifier(fill_size());
}
} // namespace examples::gallery::detail
