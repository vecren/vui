module vui.render:effects.backdrop_blur;
import :visibility;

using namespace rstd::prelude;

namespace vui::gpu::detail {
struct BackdropBlur {
    struct Kernel {
        float sigma {};
        Index radius {};
    };
    VkExtent2D capture {}, filtered {};
    Index x {}, y {};
    Kernel horizontal, vertical;
    Serial samples {};

    static auto plan(const DrawData &, Scalar sigma, Size logical, VkExtent2D target, slice<GpuClip> clips,
                     slice<visibility::ClipCoverage> coverage, Index clip) -> Option<BackdropBlur>;
    void filter(DrawData &, bool vertical_pass) const;
    void composite(DrawData &) const;
};

auto backdrop_snapshot(VkExtent2D extent, Index x = 0, Index y = 0) -> DrawData;
inline constexpr Serial backdrop_sample_budget = 64 * 1024 * 1024;
} // namespace vui::gpu::detail
