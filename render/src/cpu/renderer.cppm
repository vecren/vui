export module vui.render:cpu.renderer;
import :common.scene;
import vui;
import rstd;

using namespace rstd::prelude;

export namespace vui::canvas {
auto render_cpu(const Scene &scene) -> Result<Pixels, Error>;
}
