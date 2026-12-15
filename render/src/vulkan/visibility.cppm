module vui.render:vulkan.visibility;
import :common.visibility;
import :vulkan.renderer;
using namespace rstd::prelude;

namespace vui::gpu::detail::visibility {
auto center_on_surface(const DrawData &data) -> bool;
auto center_in(const DrawData &data, RasterBounds bounds) -> bool;
auto quad_inside(const DrawData &data, VkExtent2D extent, RasterBounds bounds) -> bool;
struct QuadMapping {
    DrawData key;
    Range a, c, b, d;
    Range mx { 0 }, my { 0 };
    bool valid { true };
    explicit QuadMapping(const DrawData &data);
    auto matches(const DrawData &data) const -> bool;
    auto quad(const DrawData &data, VkExtent2D extent) const -> Option<RasterBounds>;
};
struct ClipTolerance {
    double aa_margin {}, shape_magnitude {};
};
struct ClipCoverage {
    RasterBounds outer;
    Option<RasterBounds> keep;
    Index parent { no_clip };
    ClipTolerance tolerance;
    bool empty {};
    Option<RasterBounds> inner;
};
void prepare_clip(ClipCoverage &coverage, const GpuClip &clip, float scale_x, float scale_y, bool restrict_outer);
void prepare_clips(MemoryVector<ClipCoverage> &prepared, slice<GpuClip> clips, slice<ClipInstance> instances,
                   RasterBounds surface, float scale_x, float scale_y, bool build_inner);
auto clip_tolerance(const GpuClip &clip, float scale_x, float scale_y) -> ClipTolerance;
auto clipped(RasterBounds pixels, const GpuClip &clip, ClipTolerance tolerance, float scale_x, float scale_y) -> bool;
} // namespace vui::gpu::detail::visibility
