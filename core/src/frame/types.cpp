module;
#include <rstd/macro.hpp>

module vui;
import :frame.types;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {
auto FrameImage::content_position(Point surface, ContentBounds bounds) const -> Option<Point> {
    auto inverse = local_to_surface.inverse();
    return inverse ? placement.content_position(inverse->map(surface), bounds) : None<Point>();
}
auto FramePlan::image(RenderId node, Serial image_id) const -> Result<Option<FrameImage>, FrameError> {
    Option<FrameImage> result;
    for (const auto &pass : data_->passes)
        for (const auto &draw : pass.draws)
            if (draw.is_Image()) {
                const auto &image = draw.as_Image();
                if (image.node != node || image.data.id() != image_id)
                    continue;
                if (result)
                    return Err(FrameError::InvalidContent);
                result = Some(FrameImage{identity(),
                                         ImageData(image.data),
                                         {image.destination, image.source, image.edges},
                                         image.transform,
                                         image.node_to_surface});
            }
    return Ok(rstd::move(result));
}

namespace {
using Bounds = FrameClipBounds;
using Reason = FrameDamageReason;
using rstd::cmp::max;
using rstd::cmp::min;

auto intersect(Bounds a, Bounds b) -> Bounds {
    return {max(a.left, b.left), max(a.top, b.top), min(a.right, b.right), min(a.bottom, b.bottom)};
}
auto empty_bounds(Bounds b) -> bool { return b.left >= b.right || b.top >= b.bottom; }
auto enclose(Bounds a, Bounds b) -> Bounds {
    if (empty_bounds(b))
        return a;
    if (empty_bounds(a))
        return b;
    return {min(a.left, b.left), min(a.top, b.top), max(a.right, b.right), max(a.bottom, b.bottom)};
}

auto surface_mask_wrapper(const FramePlan &plan) -> bool {
    const auto clip = plan.surface_clip();
    const auto draws = plan.draws(0);
    if (clip == no_clip || plan.pass_count() < usize(2) || draws.len() != usize(1) || !draws[usize()].is_Composite())
        return false;
    const auto &draw = draws[usize()].as_Composite();
    const auto &mask = plan.clips()[usize(clip)];
    const auto surface = plan.surface();
    const auto [w, h] = surface.logical_size;
    return draw.source_pass == 1 && draw.opacity == 1 && draw.clip == clip && draw.blend == LayerBlend::Normal &&
           draw.mask == MaskMode::None && draw.mask_pass == no_clip && !draw.filter && !draw.region &&
           draw.effect_transform == Transform{} && draw.blend_space == LayerColorSpace::LinearRgb &&
           draw.mask_space == LayerColorSpace::Srgb && !mask.path && mask.parent == no_clip &&
           mask.transform == Transform{} && mask.shape == Shape::rounded_rect({0, 0, w, h}, surface.corners).normalized();
}

auto unsupported_content(const FramePlan &plan, Index first_pass) -> Reason {
    bool layer = plan.pass_count() != usize(first_pass + 1);
    bool backdrop{}, complex{};
    for (usize pass(first_pass); pass < plan.pass_count(); ++pass) {
        for (const auto &draw : plan.draws(static_cast<Index>(pass.to_primitive()))) {
            if (draw.is_External())
                return Reason::External;
            if (draw.is_BackdropBlur())
                backdrop = true;
            else if (draw.is_Composite())
                layer = true;
            else if (draw.is_Shape())
                complex |= draw.as_Shape().gradient.is_some();
            else if (draw.is_Image())
                complex |= draw.as_Image().blend != ImageBlend::SourceOver;
            else if (!draw.is_Text())
                complex = true;
        }
    }
    return backdrop ? Reason::Backdrop : layer ? Reason::Layer : complex ? Reason::Complex : Reason::None;
}

auto axis_aligned(Transform t) -> bool { return t.b == 0 && t.c == 0 && t.a > 0 && t.d > 0; }
auto magnitude(Scalar value) -> Scalar { return __builtin_fabs(value); }

struct RasterEnvelope {
    Bounds surface;
    Scalar pixel;

    auto project(Rect rect, Transform t) const -> Result<Bounds, Reason> {
        if (!rect.valid() || !t.valid())
            return Err(Reason::UncertainBounds);
        if (!axis_aligned(t))
            return Err(Reason::Complex);
        const auto local = magnitude(rect.x) + magnitude(rect.y) + rect.width + rect.height;
        const auto translation = magnitude(t.tx) + magnitude(t.ty);
        const auto scale = max(t.a, t.d);
        if (min(t.a, t.d) < 0x1p-4 || scale > 0x1p4 || local > 0x1p20 || translation > 0x1p24)
            return Err(Reason::UncertainBounds);
        if (rect.width == 0 || rect.height == 0)
            return Ok(Bounds{});

        // Bound the axis-aligned AA quad and rect clip AA (including the local derivative floor).
        // Extra pixels cover rasterization and final sampling; the magnitude term budgets float conversion and math.
        const auto slop = (surface.right + surface.bottom + local * scale + translation + pixel) * 0x1p-16;
        const auto pad = 4 * pixel + 0.0001 * scale + slop;
        return Ok(intersect(surface, {t.a * rect.x + t.tx - pad, t.d * rect.y + t.ty - pad,
                                      t.a * (rect.x + rect.width) + t.tx + pad,
                                      t.d * (rect.y + rect.height) + t.ty + pad}));
    }
};

struct DamageClip {
    Bounds bounds;
    Reason reason{};
};

auto clip_envelopes(slice<ClipInstance> clips, RasterEnvelope raster) -> Vec<DamageClip> {
    Vec<DamageClip> masks;
    masks.reserve(clips.len());
    for (const auto &clip : clips) {
        const auto parent = clip.parent == no_clip ? DamageClip{raster.surface} : masks[usize(clip.parent)];
        if (parent.reason != Reason::None) {
            masks.push(DamageClip(parent));
        } else if (clip.path || clip.shape.kind != ShapeKind::Rectangle || clip.transform.a != clip.transform.d) {
            masks.push({{}, Reason::Complex});
        } else {
            // Use the actual clip, not the optional planner culling bounds.
            auto bounds = raster.project(clip.shape.bounds, clip.transform);
            masks.push(bounds ? DamageClip{intersect(parent.bounds, *bounds)} : DamageClip{{}, bounds.unwrap_err()});
        }
    }
    return masks;
}

auto same_clips(slice<ClipInstance> a, Index ai, slice<ClipInstance> b, Index bi) -> bool {
    while (ai != no_clip && bi != no_clip) {
        const auto &x = a[usize(ai)], &y = b[usize(bi)];
        if (x.shape != y.shape || x.transform != y.transform || x.path.is_some() != y.path.is_some() ||
            (x.path && !x.path->same_content(*y.path)))
            return false;
        ai = x.parent;
        bi = y.parent;
    }
    return ai == bi;
}

struct DamageReplay {
    slice<FrameDraw> draws;
    slice<ClipInstance> clips;
    RasterEnvelope raster;
    Vec<DamageClip> masks;

    auto coverage(usize i) -> Result<Bounds, Reason> {
        const auto &draw = draws[i];
        const auto bounded = [&](Rect rect, Transform transform, Index clip) -> Result<Bounds, Reason> {
            const auto bounds = rstd_try(raster.project(rect, transform));
            if (clip == no_clip)
                return Ok(Bounds(bounds));
            if (masks.is_empty())
                masks = clip_envelopes(clips, raster);
            const auto &mask = masks[usize(clip)];
            if (mask.reason != Reason::None)
                return Err(mask.reason);
            return Ok(intersect(bounds, mask.bounds));
        };
        if (draw.is_Shape()) {
            const auto &shape = draw.as_Shape();
            return bounded(shape.shape.bounds, shape.transform, shape.clip);
        }
        const auto &image = draw.as_Image();
        return bounded(image.destination, image.transform, image.clip);
    }

    auto next_text(usize i) const -> usize {
        while (i < draws.len() && !draws[i].is_Text())
            ++i;
        return i;
    }
};

auto same_draw(const DamageReplay &old, usize i, const DamageReplay &now, usize j) -> bool {
    const auto &before = old.draws[i], &after = now.draws[j];
    const auto same_placement = [&](const auto &a, const auto &b) {
        return a.transform == b.transform && same_clips(old.clips, a.clip, now.clips, b.clip);
    };
    if (before.is_Shape() && after.is_Shape()) {
        const auto &a = before.as_Shape(), &b = after.as_Shape();
        return a.shape == b.shape && a.color == b.color && a.border_width == b.border_width && same_placement(a, b);
    }
    if (before.is_Image() && after.is_Image()) {
        const auto &a = before.as_Image(), &b = after.as_Image();
        return a.data.id() == b.data.id() && a.destination == b.destination && a.source == b.source &&
               a.sampling == b.sampling && a.tint == b.tint && a.edges == b.edges && a.clamp_source == b.clamp_source &&
               a.radial == b.radial && same_placement(a, b);
    }
    if (before.is_Text() && after.is_Text()) {
        const auto &a = before.as_Text(), &b = after.as_Text();
        return a.layout.id() == b.layout.id() && a.origin == b.origin && a.color == b.color && a.effects == b.effects &&
               a.colors == b.colors && a.tint == b.tint && same_placement(a, b);
    }
    return false;
}

auto accumulate(Bounds &damage, DamageReplay &old, usize i, usize old_end, DamageReplay &now, usize j, usize new_end)
    -> Result<empty, Reason> {
    while (i < old_end && j < new_end && same_draw(old, i, now, j)) {
        ++i;
        ++j;
    }
    while (i < old_end && j < new_end && same_draw(old, old_end - usize(1), now, new_end - usize(1))) {
        --old_end;
        --new_end;
    }
    // Match in order, and keep both sides of any change. Do not subtract occlusion.
    while (i < old_end || j < new_end) {
        const auto has_old = i < old_end, has_new = j < new_end;
        if (!has_old || !has_new || !same_draw(old, i, now, j)) {
            if (has_old)
                damage = enclose(damage, rstd_try(old.coverage(i)));
            if (has_new)
                damage = enclose(damage, rstd_try(now.coverage(j)));
        }
        i += usize(has_old ? 1 : 0);
        j += usize(has_new ? 1 : 0);
    }
    return Ok(empty{});
}
} // namespace

auto damage_reason_label(FrameDamageReason reason) -> ref<str> {
    switch (reason) {
    case Reason::None: return "none"_str;
    case Reason::NoBaseline: return "no_baseline"_str;
    case Reason::SurfaceChanged: return "surface_changed"_str;
    case Reason::Complex: return "complex"_str;
    case Reason::External: return "external"_str;
    case Reason::UncertainBounds: return "uncertain_bounds"_str;
    case Reason::SurfaceCovered: return "surface_covered"_str;
    case Reason::TextChanged: return "text_changed"_str;
    case Reason::Layer: return "layer"_str;
    case Reason::Backdrop: return "backdrop"_str;
    }
}

auto FramePlan::damage_from(const FramePlan &previous) const -> FrameDamage {
    const auto &surface = data_->surface;
    const auto [width, height] = surface.logical_size;
    const auto full = [&](Reason reason) -> FrameDamage { return {FrameDamageKind::Full, reason, {0, 0, width, height}}; };
    if (surface != previous.data_->surface)
        return full(Reason::SurfaceChanged);
    if (identity().scene_session != previous.identity().scene_session)
        return full(Reason::NoBaseline);
    // The same synthetic surface mask can only reduce scene damage. Do not use it to tighten the bound.
    const Index old_pass = surface_mask_wrapper(previous) ? 1 : 0;
    const Index new_pass = surface_mask_wrapper(*this) ? 1 : 0;
    const auto before_reason = unsupported_content(previous, old_pass), after_reason = unsupported_content(*this, new_pass);
    if (before_reason == Reason::External || after_reason == Reason::External)
        return full(Reason::External);
    if (before_reason == Reason::Backdrop || after_reason == Reason::Backdrop)
        return full(Reason::Backdrop);
    if (before_reason == Reason::Layer || after_reason == Reason::Layer || old_pass != new_pass)
        return full(Reason::Layer);
    if (before_reason != Reason::None || after_reason != Reason::None)
        return full(Reason::Complex);

    const auto pw = surface.pixel_size ? Scalar(surface.pixel_size->width) : __builtin_ceil(width * surface.scale);
    const auto ph = surface.pixel_size ? Scalar(surface.pixel_size->height) : __builtin_ceil(height * surface.scale);
    if (min(width, height) < 0x1p-8 || max(width, height) > 0x1p20 || min(pw, ph) < 1 || max(pw, ph) > 65535)
        return full(Reason::UncertainBounds);
    const RasterEnvelope raster{{0, 0, width, height}, max(width / pw, height / ph)};
    DamageReplay old{previous.draws(old_pass), previous.clips(), raster}, now{draws(new_pass), clips(), raster};
    Bounds damage;
    usize i{}, j{};
    while (true) {
        // Unchanged text is a draw-order anchor, not a source of ink bounds for changed glyphs.
        const auto old_text = old.next_text(i), new_text = now.next_text(j);
        const auto old_done = old_text == old.draws.len(), new_done = new_text == now.draws.len();
        if (old_done != new_done || (!old_done && !same_draw(old, old_text, now, new_text)))
            return full(Reason::TextChanged);
        auto changed = accumulate(damage, old, i, old_text, now, j, new_text);
        if (!changed)
            return full(changed.unwrap_err());
        if (old_done)
            break;
        i = old_text + usize(1);
        j = new_text + usize(1);
    }
    if (empty_bounds(damage))
        return {};
    if (damage.left == 0 && damage.top == 0 && damage.right == width && damage.bottom == height)
        return full(Reason::SurfaceCovered);
    return {FrameDamageKind::Partial, Reason::None,
            {damage.left, damage.top, damage.right - damage.left, damage.bottom - damage.top}};
}
} // namespace vui
