module vui.render;
import :common.plan;
import vui;
import rstd;

using namespace rstd::prelude;

namespace vui::canvas {
auto plan(DisplayList list, SurfaceInfo target, Color current) -> Result<FramePlan, Error> {
    if (!target.valid() || !current.valid())
        return Err(Error { ErrorKind::Invalid });
    RenderScene scene(1);
    TransactionBuilder edit({ 1, 0, 1, 1 });
    constexpr RenderId root { 1, 0, 1 };
    RenderProperties properties;
    properties.paint_color = current;
    edit.create(root, properties, rstd::move(list));
    edit.root(Some(RenderId(root)));
    if (scene.apply(rstd::move(edit).finish()).is_err())
        return Err(Error { ErrorKind::Invalid });
    auto result = FramePlanner {}.build(scene, target, 1);
    if (result.is_err()) {
        const auto error = rstd::move(result).unwrap_err();
        return Err(Error { error == FrameError::Limit ? ErrorKind::Limit : ErrorKind::Invalid });
    }
    return Ok(rstd::move(result).unwrap());
}
}
