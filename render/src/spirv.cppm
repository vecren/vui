export module vui.render.spirv;
import vrento;

export namespace vui::gpu::shaders {
template <decltype(sizeof(0)) N>
using Code = vrento::SpirvCode<N>;

template <decltype(sizeof(0)) N>
consteval auto decode(const unsigned char (&bytes)[N]) {
    return vrento::decode_spirv(bytes);
}
}
