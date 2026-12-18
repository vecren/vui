export module vui.examples.canvas;
import vui.examples;
import vui.render;
import rstd;

using namespace vui;
using namespace rstd::prelude;

namespace {
constexpr Index width = 640, height = 400;

auto artwork() -> canvas::Scene {
    DisplayListRecorder c;
    c.rect({ 0, 0, width, height }, Color::from_srgba8(19, 21, 35).unwrap());
    const GradientStop stops[] {
        { 0, Color::from_srgba8(69, 58, 151).unwrap() },
        { .57, Color::from_srgba8(247, 121, 120).unwrap() },
        { 1, Color::from_srgba8(255, 193, 114).unwrap() }
    };
    auto sky = Gradient::linear({ 330, 42 }, { 300, 312 }, slice<GradientStop>::from_array(stops)).unwrap();
    const auto window = Shape::rounded_rect({ 44, 40, 552, 320 }, 24);
    c.save();
    c.clip(window);
    c.fill(Shape::rectangle({ 44, 40, 552, 320 }), GradientPaint(rstd::move(sky)));
    c.fill(Shape::ellipse({ 329, 108, 164, 164 }), Color::from_srgba8(255, 235, 168).unwrap());
    const PathCommand ridge[] {
        { PathVerb::Move, { 0, 251 } }, { PathVerb::Line, { 194, 144 } },
        { PathVerb::Line, { 320, 222 } }, { PathVerb::Line, { 391, 179 } },
        { PathVerb::Line, { 443, 216 } }, { PathVerb::Line, { 648, 146 } },
        { PathVerb::Line, { 648, 400 } }, { PathVerb::Line, { 0, 400 } }, { PathVerb::Close }
    };
    auto path = vui::Path::create(slice<PathCommand>::from_array(ridge)).unwrap();
    c.fill_path(path, Color::from_srgba8(102, 53, 111).unwrap());
    c.transform({ -1, 0, 0, 1, 640, 52 });
    c.fill_path(path, Color::from_srgba8(53, 42, 86).unwrap());
    c.transform({ -1, 0, 0, 1, 640, 59 });
    c.fill_path(path, Color::from_srgba8(28, 29, 55).unwrap());
    c.restore();
    return canvas::encode(rstd::move(c).finish().unwrap(), { { width, height }, 1, 1 }).unwrap();
}
}

int main(int argc, char **argv) {
    unsigned limit {};
    if (!examples::frame_limit(argc, argv, limit))
        return 2;
    examples::Application app;
    if (!app.open("VUI Canvas", width, height))
        return 1;

    auto &doc = app.session.document();
    const auto style = NodeStyleBuilder {}.width(width).height(height).build();
    const auto scene = artwork();
#if LITO_FEAT_COMPUTE
    canvas::Compute producer(app.native().device_session().unwrap());
    auto source = ContentSource::create(new_session()).unwrap();
    auto root = doc.create<SceneViewport>(style).unwrap();
    doc.set_scene_source(root, Some(ContentSource(source))).unwrap();
    auto publish = [&](Serial version) {
        auto texture = producer.render(scene).unwrap();
        auto frame = gpu::NativeTextureFrame::wrap(rstd::move(texture), {
            .producer_session = source.producer_session(), .frame_version = version
        }).unwrap();
        source.publish(rstd::move(frame)).unwrap();
    };
#elif LITO_FEAT_CPU
    auto root = doc.create<Image>(style).unwrap();
    auto publish = [&](Serial) {
        auto pixels = canvas::render_cpu(scene).unwrap();
        doc.set_image(root, Some(rstd::move(pixels).into_image().unwrap())).unwrap();
    };
#else
#error "Enable cpu or compute for the canvas view"
#endif
    Serial version = 1;
    publish(version);
    doc.mount(root).unwrap();
    return app.run(limit, [](const SurfaceInfo &) {}, [](const AdvanceResult &) {}, [&] {
        if (version < limit)
            publish(++version);
    });
}
