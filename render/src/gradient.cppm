module vui.render:gradient;
import :renderer;

using namespace rstd::prelude;

namespace vui::gpu::detail {
struct GradientWord {
    float value[4];
};
static_assert(sizeof(GradientWord) == 16);

auto append_gradient(MemoryVector<GradientWord> &words, const Gradient &gradient, Transform to_world, usize max_words)
    -> Result<float, Error>;
}
