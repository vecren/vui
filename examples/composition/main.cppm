export module vui.examples.composition;
import vui.examples;
import vui.compose;
import vui.testing;
import vui.examples.composition.view;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace {
auto mount_example(vui::UiDocument &ui) -> vui::UiId {
    auto service = Box<vectext::SystemTextService>::make();
    ui.set_text_service(Box<vui::TextService>::from_raw(
        rstd::move(service).into_raw().template cast<vui::TextService>())).unwrap();
    auto root = ui.create<vui::CustomLayout>(vui::NodeStyleBuilder{
        examples::block(800, 720, examples::theme::canvas)}.build()).unwrap();
    ui.install_layout(root, vui::ReferenceCanvas{{800, 720}, vui::CanvasFit::Contain,
        {.5, .5}, true, Some(vui::Scalar(1.2))}).unwrap();
    ui.mount(root).unwrap();
    return root;
}

auto authoring_smoke() -> int {
    using namespace vui;

    UiSession session;
    auto root = mount_example(session.document());
    auto composition = compose::Composition::create(session, root).unwrap();
    composition.set_content(composition_example::Screen()).unwrap();
    testing::UiTest test(session, {{800, 720}, 1, 1});

    auto check = [](bool ok, ref<str> message) {
        if (!ok)
            rstd::io::eprintln("composition authoring: {}", message);
        return ok;
    };
    auto activate = [&](ref<str> name) {
        auto id = test.find(name, Some(SemanticsRole::Button));
        return id.is_ok() && test.perform(id.unwrap(), SemanticsAction::Activate).is_ok() &&
               examples::composition_status(composition).is_ok();
    };
    if (!check(test.pump().is_ok() && examples::composition_status(composition).is_ok(), "initial composition"_str))
        return 1;

    auto third = test.find("Counter 03"_str, Some(SemanticsRole::Generic)).unwrap();
    auto fifth = test.find("Counter 05"_str, Some(SemanticsRole::Generic)).unwrap();
    auto style = session.document().base_style(third.node).unwrap();
    if (!check(style.layout.width == Some(Scalar(234)) && style.layout.height == Some(Scalar(158)) &&
                   style.layout.max_height == Some(Scalar(158)) && style.layout.padding == 18 && style.layout.gap == 9 &&
                   style.background == examples::theme::surface && style.radius == 12,
               "size modifiers preserve the counter's background, radius and spacing"_str))
        return 1;

    auto first_layout = test.snapshot();
    if (!check(first_layout.get(third)->bounds.x < first_layout.get(fifth)->bounds.x, "initial counter order"_str) ||
        !check(activate("Increase counter 03"_str) && activate("Increase counter 05"_str), "increment counters"_str) ||
        !check(activate("Reverse"_str), "reverse counters through the deferred slot"_str))
        return 1;

    auto reversed = test.snapshot();
    const auto *three = reversed.get(third);
    const auto *five = reversed.get(fifth);
    if (!check(three && five && three->bounds.x > five->bounds.x && three->properties.value.as_str() == "1"_str &&
                   five->properties.value.as_str() == "1"_str,
               "reordered counters keep their mounted identities and local state"_str) ||
        !check(activate("Hide 05"_str) && test.snapshot().get(fifth) == nullptr, "remove the conditional child"_str) ||
        !check(activate("Show 05"_str), "restore the conditional child"_str))
        return 1;

    auto restored = test.snapshot();
    auto recreated = test.find("Counter 05"_str, Some(SemanticsRole::Generic)).unwrap();
    if (!check(recreated != fifth && restored.get(recreated)->properties.value.as_str() == "0"_str &&
                   restored.get(third) && restored.get(third)->properties.value.as_str() == "1"_str,
               "only the removed counter gets fresh state"_str))
        return 1;

    rstd::io::println("composition authoring smoke passed");
    return 0;
}
} // namespace

int main(int argc, char **argv) {
    if (argc == 2 && rstd::ffi::CStr::from_ptr(argv[1]).to_str().unwrap_or(""_str) == "--smoke-authoring"_str)
        return authoring_smoke();
    unsigned limit{};
    if (!examples::frame_limit(argc, argv, limit)) return 2;
    examples::Application app;
    if (!app.open("vui composition", 800, 720)) return 1;
    auto &ui = app.session.document();
    auto root = mount_example(ui);
    auto composition = vui::compose::Composition::create(app.session, root).unwrap();
    composition.set_content(composition_example::Screen()).unwrap();
    vui::Serial reported{};
    auto result = app.run(limit, [&](const vui::SurfaceInfo &surface) {
        ui.set_layout(root, vui::LayoutStyleBuilder{}.width(surface.logical_size.width)
            .height(surface.logical_size.height).build()).unwrap();
    }, [&](const vui::AdvanceResult &) -> Result<empty, vui::UiError> {
        auto status = examples::composition_status(composition);
        if (status.is_err()) return status;
        auto committed = composition.last_result();
        if (committed.is_some() && committed->is_ok()) {
            auto report = committed->unwrap();
            if (report.attempt != reported) {
                reported = report.attempt;
                rstd::io::eprintln("composition committed attempt={} evaluations={} comparisons={} skipped={} created={} updated={} destroyed={}",
                    report.attempt, report.evaluations, report.comparisons, report.skipped,
                    report.created, report.updated, report.destroyed);
            }
        }
        return Ok(empty{});
    }, [] {});
    if (result) (void)examples::composition_status(composition);
    return result;
}
