export module vui:paint.gradient_buffer;
import :paint.gradient;
import :memory;

using namespace rstd::prelude;

export namespace vui::gpu {
struct GradientWord {
    float value[4];
};
static_assert(sizeof(GradientWord) == 16);

struct GradientLimit {
    ref<str> name;
    f64 actual, maximum;
};

auto encode_gradient(MemoryVector<GradientWord> &words, const Gradient &gradient, Transform to_world, usize max_words)
    -> Result<float, GradientLimit>;
}
