module;
#include <rstd/macro.hpp>
module vui.render:webgpu.layers;
import :common.layers;
import :webgpu.passes;
import :webgpu.shaders;
import :webgpu.visibility;
import vui;
import vrento;
import rstd;
import wasmto;

using namespace rstd::prelude;
using rstd::sync::Arc;
using wasmto::JsError;

namespace vui::gpu {
namespace wg = vrento::webgpu;

template <class Data>
class LayerCache {
    struct Pending {
        wg::Submission ticket;
        Vec<Arc<wg::Texture>> colors;
    };
    Vec<Arc<wg::Texture>> targets_;
    Vec<Pending> pending_;

  public:
    using Entry = detail::layers::Entry<wg::Texture, Data>;
    Vec<Entry> entries;

    auto allocate(const wg::DeviceSession &device, PixelSize pixels) -> Result<Arc<wg::Texture>, JsError> {
        auto texture = rstd_try(wg::Texture::create(device, { u32(pixels.width), u32(pixels.height), scene_format }));
        auto color = Arc<wg::Texture>::make_in(memory_allocator(MemoryKind::RenderCache), rstd::move(texture));
        targets_.push(color.clone());
        return Ok(rstd::move(color));
    }

    void submitted(const wg::Submission &ticket, Vec<Entry> next) {
        entries = rstd::move(next);
        if (entries.is_empty())
            return;
        Pending flight { ticket };
        for (const auto &entry : entries)
            flight.colors.push(entry.color.clone());
        pending_.push(rstd::move(flight));
    }

    // A new graph can replace the old one before its last submission is acknowledged.
    auto trim() -> Result<empty, JsError> {
        for (auto n = targets_.len(); n > usize(); --n) {
            const auto i = n - usize(1);
            if (targets_[i].strong_count() == usize(1)) {
                rstd_try(targets_[i]->destroy());
                targets_.remove(i);
            }
        }
        return Ok(empty {});
    }

    auto complete(const wg::Submission &ticket) -> Result<empty, JsError> {
        pending_.retain([&](const Pending &entry) { return !entry.ticket.same(ticket); });
        return trim();
    }
    auto close(bool lost) -> Result<empty, JsError> {
        pending_.clear();
        entries.clear();
        if (lost)
            targets_.clear();
        return trim();
    }
};

template <class Data>
struct LayerFrame {
    using Entry = typename LayerCache<Data>::Entry;
    struct Use {
        Option<RetainedLayerSource> source;
        const Entry *hit {};
    };

    LayerCache<Data> &cache;
    const wg::DeviceSession &device;
    detail::layers::Raster raster;
    detail::layers::Budget budget;
    Vec<Use> uses;
    Vec<Entry> next;

    auto cost() const -> Serial { return Serial(raster.extent.width) * raster.extent.height * 8; }

    void select(const FramePlan &plan, usize first) {
        uses.resize_with(plan.pass_count(), [] { return Use {}; });
        for (auto i = first + usize(1); i < plan.pass_count() && budget.fits(cost()); ++i) {
            auto &use = uses[i];
            use.source = plan.retained_layer(Index(i.to_primitive()));
            if (!use.source)
                continue;
            use.hit = detail::layers::hit(cache.entries.as_slice(), *use.source, raster);
            if (use.hit)
                budget.reserve(cost());
        }
    }

    void observe(usize pass, const FrameDraw &draw) {
        auto &use = uses[pass];
        if (use.source && !draw.is_Shape() && !draw.is_LinearWave() && !draw.is_ShapeShadow() &&
            !draw.is_Path() && !draw.is_Text())
            use.source = None();
    }

    void reuse(usize pass, Layer &layer, auto &stats) {
        const auto &entry = *uses[pass].hit;
        layer.target = Some(entry.color.clone());
        layer.reused = true;
        next.push(entry.clone());
        ++stats.retained_layer_hits;
    }

    auto snapshot(const Layer &layer, slice<Data> items) const -> Option<Arc<detail::layers::Shapes<Data>>> {
        for (const auto &material : layer.materials)
            if (material.kind != Shader::Shape)
                return None();
        return detail::layers::capture<Data>(items, [&](const Data &item) -> Option<detail::layers::ShapeSample<Data>> {
            if (item.shape.w != 0 || item.mask.z != 0)
                return None();
            auto bounds = detail::visibility::web_quad(item.origin, item.axes, item.margin, raster.extent);
            if (!bounds)
                return None();
            return Some(detail::layers::ShapeSample<Data> { item, *bounds });
        });
    }

    auto update(usize pass, Layer &layer, slice<Data> items, auto &stats) -> Result<empty, JsError> {
        const auto &source = uses[pass].source;
        if (!source || items.is_empty() || !budget.fits(cost()))
            return Ok(empty {});
        const auto *old = detail::layers::find(cache.entries.as_slice(), *source);
        auto shapes = snapshot(layer, items);
        const auto extent = raster.extent;
        if (old && old->raster.extent == extent) {
            // Writes and earlier readers are ordered on the same device queue.
            layer.target = Some(old->color.clone());
            layer.draws.damage = detail::layers::damage(*old, raster, shapes,
                                                       { 0, 0, Scalar(extent.width), Scalar(extent.height) });
        } else {
            layer.target = Some(rstd_try(cache.allocate(device, extent)));
        }
        budget.reserve(cost());
        next.push({ *source, raster, layer.target->clone(), rstd::move(shapes) });
        detail::layers::record_update(stats, extent, layer.draws.damage);
        return Ok(empty {});
    }
};
} // namespace vui::gpu
