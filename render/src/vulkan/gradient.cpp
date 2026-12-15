module vui.render;
import :vulkan.gradient;

using namespace rstd::prelude;

namespace vui::gpu::detail {
auto append_gradient(MemoryVector<GradientWord> &words, const Gradient &gradient, Transform to_world, usize max_words)
    -> Result<float, Error> {
    auto encoded = encode_gradient(words, gradient, to_world, max_words);
    if (encoded.is_err()) {
        auto limit = encoded.unwrap_err();
        return Err(Error::limit_exceeded(limit.name, limit.actual, limit.maximum));
    }
    return Ok(encoded.unwrap());
}
}
