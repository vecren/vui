module vui.render:vulkan.gradient;
import :vulkan.renderer;

using namespace rstd::prelude;

namespace vui::gpu::detail {
auto append_gradient(MemoryVector<GradientWord> &words, const Gradient &gradient, Transform to_world, usize max_words)
    -> Result<float, Error>;
}
