module;
#include <rstd/macro.hpp>
module vui.render:common.blocks;
import :common.memory;
import :common.stats;
import vui;
import rstd;

using namespace rstd::prelude;

namespace vui::gpu::detail {
struct ShapeGeometry {
    Shape outer;
    CornerRadii inner;
    Scalar border {};

    static auto resolve(const auto &value) -> ShapeGeometry {
        ShapeGeometry shape { value.shape.normalized() };
        if (value.border_width > 0) {
            const auto inside = shape.outer.inset(value.border_width);
            if (!inside.empty()) {
                shape.inner = inside.radii;
                shape.border = value.border_width;
            }
        }
        return shape;
    }
};

// Valid only during the FramePlan visit. Cached items keep local coordinates, never frame indices.
struct ResolvedDraw {
    const FrameDraw &draw;
    Transform transform;
    Index clip;
    bool local_text_raster;

    static auto place(const FrameDraw &draw, const FrameDrawPlacement &at) -> ResolvedDraw {
        return draw.visit([&](auto, const auto &value) -> ResolvedDraw {
            const auto transform = [&] {
                if constexpr (requires { value.source_to_parent; })
                    return value.source_to_parent;
                else
                    return value.transform;
            }();
            return { draw, at.map_transform(transform), at.map_clip(value.clip), at.local_text_raster };
        });
    }

    auto image_destination(const auto &value, Scalar sx, Scalar sy) const -> Rect {
        return value.snap_to_pixel ? image_raster_destination(value.destination, transform, sx, sy) : value.destination;
    }
};

struct RetainedCull {
    struct ClipKey {
        Shape shape;
        Transform transform;
        Option<FrameClipCoverage> coverage;
    };
    struct Batch {
        Index first, count;
    };
    MemoryVector<ClipKey> ancestors = cache_vector<ClipKey>();
    MemoryVector<Index> visible = cache_vector<Index>();
    MemoryVector<Batch> batches = cache_vector<Batch>();
    Point translation;
    Serial surface_culled {}, clip_culled {};
    bool all_visible {}, clip_elision {};

    auto matches(slice<ClipInstance> clips, const FrameDrawPlacement &placement, bool elision) const -> bool {
        if (translation != placement.translation || elision != clip_elision)
            return false;
        auto inherited = placement.inherited_clip;
        for (const auto &key : ancestors) {
            if (usize(inherited) >= clips.len())
                return false;
            const auto &clip = clips[usize(inherited)];
            if (clip.path || clip.shape != key.shape || clip.transform != key.transform || clip.coverage != key.coverage)
                return false;
            inherited = clip.parent;
        }
        return inherited == no_clip;
    }

    static auto capture(slice<ClipInstance> clips, const FrameDrawPlacement &placement, bool elision)
        -> Option<RetainedCull> {
        RetainedCull result;
        result.translation = placement.translation;
        result.clip_elision = elision;
        auto inherited = placement.inherited_clip;
        while (inherited != no_clip) {
            if (usize(inherited) >= clips.len())
                return None();
            const auto &clip = clips[usize(inherited)];
            if (clip.path || (clip.parent != no_clip && clip.parent >= inherited))
                return None();
            result.ancestors.push({ clip.shape, clip.transform, clip.coverage });
            inherited = clip.parent;
        }
        return Some(rstd::move(result));
    }

    void finish(usize count, Serial surface, Serial clipped) {
        surface_culled = surface;
        clip_culled = clipped;
        all_visible = visible.len() == count;
        if (all_visible)
            visible = cache_vector<Index>();
    }
};

struct BlockState {
    Option<RetainedCull> cull;
    Serial used {};
    bool cache_visibility { true };
};

struct DrawBlock {
    slice<FrameDraw> draws;
    const FrameDrawPlacement &placement;
    Serial id;
    slice<ClipInstance> local_clips;

    static auto bounded(Scalar value) -> bool { return value >= -0x1p60 && value <= 0x1p60; }

    auto cacheable() const -> bool {
        // Frame-scoped effects, texture leases and resident receipts must always be resolved anew.
        for (const auto &draw : draws)
            if (draw.is_Composite() || draw.is_BackdropBlur() || draw.is_BackdropEffect() ||
                draw.is_Effect() || draw.is_External() || draw.is_ResidentImage())
                return false;
        return true;
    }

    static auto stable(Transform t) -> bool {
        // Extreme transforms can make inversion depend on translation overflow.
        const auto det = t.a * t.d - t.b * t.c;
        return bounded(t.a) && bounded(t.b) && bounded(t.c) && bounded(t.d) &&
               bounded(t.tx) && bounded(t.ty) && (det == 0 || f64(det).abs().to_primitive() >= 0x1p-60);
    }
};

struct BlockRaster {
    SurfaceInfo surface;
    PixelSize extent;
    friend auto operator==(const BlockRaster &, const BlockRaster &) -> bool = default;
};

template <class Block, class Context = BlockRaster>
class DrawBlocks {
    RenderMap<Serial, Block> blocks_ =
        RenderMap<Serial, Block>::make_in(memory_allocator(MemoryKind::RenderCache));
    Option<Context> context_;
    Serial epoch_ {};

  public:
    void clear() {
        blocks_.clear();
        context_ = None();
        epoch_ = {};
    }

    void begin(Context key, bool enabled = true) {
        if (!enabled || !context_ || *context_ != key || epoch_ == ~Serial {}) {
            clear();
            if (!enabled)
                return;
            context_ = Some(rstd::move(key));
        }
        if (++epoch_ % 8 == 0)
            blocks_.retain([&](Serial, const Block &block) {
                return epoch_ - block.used <= 8;
            });
    }

    auto get(Serial id) -> Block * {
        const auto found = blocks_.get_mut(id);
        return found ? (*found).as_raw_ptr() : nullptr;
    }

    template <class Error>
    auto resolve(const DrawBlock &source, slice<ClipInstance> clips, bool culling, bool elision, DrawStats &stats,
                 auto compatible, auto encode, auto replay) -> Result<empty, Error> {
        const auto &at = source.placement;
        const auto direct = [&]() -> Result<empty, Error> {
            for (const auto &draw : source.draws)
                rstd_try(encode(ResolvedDraw::place(draw, at), nullptr));
            return Ok(empty {});
        };
        if (!source.id || !context_ || !DrawBlock::bounded(at.translation.x) || !DrawBlock::bounded(at.translation.y))
            return direct();
        if (auto *block = get(source.id)) {
            if (!compatible(*block))
                return direct();
            const bool first = block->used != epoch_;
            const bool hit = culling && block->cull && block->cull->matches(clips, at, elision);
            const auto count = block->items.len().to_primitive();
            ++stats.retained_resolve_hits;
            stats.retained_resolve_items += count;
            if (hit) {
                ++stats.retained_cull_hits;
                stats.retained_cull_items += count;
                stats.resolved_items += count;
                stats.surface_culled += block->cull->surface_culled;
                stats.clip_culled += block->cull->clip_culled;
            }
            rstd_try(replay(*block, first, hit));
            block->used = epoch_;
            return Ok(empty {});
        }
        if (!source.cacheable())
            return direct();
        Block block;
        block.items.reserve(source.draws.len());
        for (const auto &clip : source.local_clips)
            block.cache_visibility &= !clip.path;
        for (const auto &draw : source.draws) {
            const auto resolved = ResolvedDraw::place(draw, {});
            if (!DrawBlock::stable(resolved.transform))
                return direct();
            rstd_try(encode(resolved, &block));
        }
        rstd_try(replay(block, true, false));
        block.used = epoch_;
        blocks_.insert(source.id, rstd::move(block));
        return Ok(empty {});
    }
};
} // namespace vui::gpu::detail
