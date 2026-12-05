export module vui.render.effect;
export import vui;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui {
struct SpirvEffectAsset {
    slice<rstd::uint32_t> words {};
    ref<str> entry_point { "main"_str };
    EffectLayout layout;
    ref<str> debug_name;
};

// The asset must come from a trusted build. This checks the Vui ABI, not all Vulkan validation rules.
auto load_spirv_effect(SpirvEffectAsset asset) -> Result<EffectProgram, EffectError>;
} // namespace vui
