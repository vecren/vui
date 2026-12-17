export module vui.host:debug;
export import vui.debug;
#if __is_target_environment(android)
import :android_application;
#else
import :application;
#endif
import :runner;
import :frames;
import vui;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::debug {
using WindowLease = host::ObservationLease;

#if __is_target_environment(android)
auto attach(host::AndroidApplication &app, Options options) -> Result<WindowLease, String> {
#else
auto attach(host::Application &app, Options options) -> Result<WindowLease, String> {
#endif
    auto endpoint = rstd::rc::make_rc<Endpoint>();
    auto observation = app.observe(
        [&app, owner = endpoint.clone()](const SurfaceInfo &surface, const AdvanceResult &) mutable {
            if (owner.get()->after_advance(surface))
                app.request_redraw();
        },
        [owner = endpoint.clone()](const host::FrameEvent &event) mutable {
            if (auto view = event.completed_view())
                owner.get()->completed(view->identity());
        },
        [owner = endpoint.clone()](const host::RunError *error) mutable {
            owner.get()->close(error != nullptr);
        });
    if (!observation)
        return Err("expected an open, idle application with no active observer"_Str);
    auto started = endpoint.get()->listen(app.session(), options);
    if (!started)
        return Err(started.unwrap_err());
    return Ok(observation.take().unwrap());
}
}
