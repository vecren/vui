export module vui.render.effect:wgsl;
import vui;
using namespace rstd::prelude;

export namespace vui {
struct WgslEffectAsset {
    ref<str> source, entry_point;
    EffectLayout layout;
};

// The entry maps normalized vec2f coordinates to premultiplied linear vec4f.
auto load_wgsl_effect(WgslEffectAsset asset) -> Result<EffectProgram, EffectError> {
    if (!asset.layout.valid())
        return Err(EffectError::InvalidBindings);
    if (asset.source.trim_ascii().is_empty() || asset.entry_point.is_empty())
        return Err(EffectError::InvalidProgram);
    bool first = true;
    for (auto c : asset.entry_point.as_bytes()) {
        const auto ch = c.to_primitive();
        if (ch != '_' && !(ch >= 'a' && ch <= 'z') && !(ch >= 'A' && ch <= 'Z') &&
            (first || ch < '0' || ch > '9'))
            return Err(EffectError::InvalidProgram);
        first = false;
    }
    return Ok(detail::EffectProgramAccess::from_validated(asset.layout, asset.source, asset.entry_point));
}
} // namespace vui
