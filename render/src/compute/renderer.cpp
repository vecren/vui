module vui.render;
import :common.scene;
import :compute.shaders;
import vui;
import vrento;
import rstd;

using namespace rstd::prelude;

namespace vui::canvas {
namespace vk = vrento::vulkan;
namespace tex = vrento::texture;

static_assert(tile_size == 16 && max_depth == 8);

namespace {
auto submit(vk::ComputeImage &kernel, const Scene &scene, const tex::TextureViewRef &target)
    -> Result<tex::SubmissionToken, tex::Error> {
    const auto size = scene.size();
    const auto words = scene.words();
    const vk::ComputeInput inputs[] { { words.as_raw_ptr(), words.len().to_primitive() * sizeof(Index) } };
    return kernel.dispatch(target, slice<vk::ComputeInput>::from_array(inputs), {},
                            (size.width + 7) / 8, (size.height + 7) / 8);
}

} // namespace

auto Compute::render(const Scene &scene) -> Result<tex::TextureViewRef, tex::Error> {
    if (scene.words().is_empty())
        return Err(tex::Error { tex::ErrorKind::Invalid });
    const auto size = scene.size();
    if (!texture_) {
        auto kernel = vk::ComputeImage::create(session_, slice<unsigned>::from_array(gpu::shaders::canvas_texture.words), 1, 0,
                                               vrento::TextureFormat::RGBA16F);
        if (!kernel)
            return Err(kernel.unwrap_err());
        texture_.insert(kernel.unwrap());
    }
    auto view = texture_->create_target(size.width, size.height);
    if (!view)
        return Err(view.unwrap_err());
    if (auto submitted = submit(*texture_, scene, *view); !submitted)
        return Err(submitted.unwrap_err());
    return view;
}

auto Compute::pixels(const Scene &scene) -> Result<Pixels, tex::Error> {
    if (scene.words().is_empty())
        return Err(tex::Error { tex::ErrorKind::Invalid });
    const auto size = scene.size();
    if (!pixels_) {
        auto kernel = vk::ComputeImage::create(session_, slice<unsigned>::from_array(gpu::shaders::canvas_pixels.words), 1, 0);
        if (!kernel)
            return Err(kernel.unwrap_err());
        pixels_.insert(kernel.unwrap());
    }
    if (size_ != size) {
        auto view = pixels_->create_target(size.width, size.height);
        if (!view)
            return Err(view.unwrap_err());
        scratch_ = view.unwrap();
        size_ = size;
    }
    if (auto submitted = submit(*pixels_, scene, scratch_); !submitted)
        return Err(submitted.unwrap_err());
    auto rgba = pixels_->readback(scratch_);
    if (!rgba)
        return Err(rgba.unwrap_err());
    return Ok(Pixels { size.width, size.height, rgba.unwrap() });
}
}
