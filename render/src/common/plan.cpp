module vui.render;
import :common.plan;
import vui;
import vecdraw.render;
import rstd;

using namespace rstd::prelude;

namespace vui::canvas {
namespace {
class Standalone final : private vecdraw::FrameBuilder {
    const DisplayList &list_;

  public:
    auto scope(vecdraw::ScopeSlot) const -> const GraphicsLayerProperties * { return nullptr; }
    auto clips(vecdraw::ClipSlot) const -> Option<vecdraw::ClipPair> { return None(); }
    auto insert(vecdraw::InlineSite) -> Option<FrameError> { return Some(FrameError::InvalidContent); }
    auto texture(vecdraw::TextureSlot slot) -> const ContentSelection * {
        const auto &source = list_.source(slot);
        return &select_texture(source.id(), [&] {
            return source.snapshot();
        });
    }

    explicit Standalone(const DisplayList &list) : list_(list) {}
    auto make(SurfaceInfo target, Color current) -> Result<vecdraw::Frame, FrameError> {
        return build(list_.recording(), target, current, Some(rstd::dyn<vecdraw::ReplayHost>::from_ref(*this)));
    }
};
}

auto plan(const DisplayList &list, SurfaceInfo target, Color current) -> Result<FramePlan, Error> {
    auto result = Standalone(list).make(target, current);
    if (!result)
        return Err(rstd::into<Error>(result.unwrap_err()));
    return Ok(FramePlan(result.unwrap()));
}
}
