export module vui.render:compute.renderer;
import :common.scene;
import vui;
import vrento;
import rstd;

using namespace rstd::prelude;

namespace vui::canvas {
namespace vk = vrento::vulkan;
namespace tex = vrento::texture;

export class Compute {
    vk::DeviceSession session_;
    Option<vk::ComputeImage> pixels_, texture_;
    tex::TextureViewRef scratch_;
    PixelSize size_ {};

  public:
    explicit Compute(vk::DeviceSession session) : session_(rstd::move(session)) {}

    // Published linear premultiplied RGBA16F views never alias the RGBA8 readback target.
    auto render(const Scene &scene) -> Result<tex::TextureViewRef, tex::Error>;
    auto pixels(const Scene &scene) -> Result<Pixels, tex::Error>;
};
}
