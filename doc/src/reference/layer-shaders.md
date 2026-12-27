# 图层片元着色器

在 Vulkan Raster 和 WebGPU 渲染器中，`Canvas::save_layer` 与 `restore` 之间的绘制结果可以作为自定义片元程序的输入。文字、路径、图像与嵌套图层都可以一起处理。过滤发生在应用图层的遮罩、不透明度与混合模式之前。

已有独立图像或内容纹理时，可用 `Canvas::texture_effect`。读取画布上已绘制的背景时，用 `BackdropEffect`。三者共用 `EffectProgram` 与 `EffectParams`，输入编号各自独立。

## 给图层增加曝光

以下着色器对线性 RGB 乘以增益，保留 Alpha。将 GLSL 编译为 Vulkan 1.1 目标的 SPIR-V。包含目录需要同时覆盖 Vui 的 `render/shaders` 和 VecDraw 的 `render/include`。前者提供 `effect.glsl` 中的 Vui 名称，后者提供 `vecdraw/effect.glsl` 中的布局与采样函数。

使用 Lito 时，可像 Gallery 的 `build.lua` 一样，将 `lito.target_preprocessor_environment(target).include_directories` 追加到着色器包含目录。目标依赖 `vui-render` 时，VecDraw 会公开它的包含目录。

```glsl
#version 450
#extension GL_GOOGLE_include_directive : require
#include "effect.glsl"

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 out_color;
layout(std140, set = 0, binding = 1) uniform Params {
    vec4 gain;
} params;
layout(set = 0, binding = 2) uniform sampler2D source_image;

void main() {
    vec2 p = vui_effect_uv(0, uv);
    vec4 b = vui_effect.inputs[0].bounds;
    bool outside = any(lessThan(p, b.xy)) || any(greaterThanEqual(p, b.zw));
    vec4 src = texture(source_image, vui_effect_clamp(0, p));
    out_color = outside ? vec4(0) : vec4(src.rgb * params.gain.x, src.a);
}
```

程序由应用在资源加载时创建，参数在数值发生变化时重新打包。下面的 `words` 是 `slice<rstd::uint32_t>`，`canvas` 是正在录制的 `Canvas`。示例为简洁使用 `unwrap()`，实际应用应处理加载、绑定和图构建错误。

```cpp
import vui;
import vui.render.effect;
using namespace vui;
using namespace rstd::prelude;
using namespace rstd::literals;

auto load_gain(slice<rstd::uint32_t> words) {
    return load_spirv_effect({
        .words = words,
        .layout = { .abi_version = 1, .sampler_count = 1, .params_bytes = 16 },
        .debug_name = "gain"_str,
    });
}

auto gain_filter(const EffectProgram &program, float gain) -> LayerFilter {
    const float data[4] { gain, 0, 0, 0 };
    auto bytes = slice<rstd::u8>::from_raw_parts(
        reinterpret_cast<const rstd::byte *>(data), usize(sizeof(data)));
    auto params = effect_params(program, rstd::bytes::Bytes::copy_from_slice(bytes)).unwrap();
    const FilterStep steps[] {
        { .kind = FilterKind::Shader, .shader = FilterShader { program, params, { 0 } } },
    };
    return LayerFilter::create(slice<FilterStep>::from_array(steps), FilterPrecision::Float16).unwrap();
}

void draw(Canvas &canvas, const LayerFilter &filter, Rect bounds) {
    canvas.save_layer({ .filter = Some(LayerFilter(filter)), .region = Some(Rect(bounds)) });
    // Draw the isolated content here.
    canvas.restore();
}
```

## Vulkan 接口约定

- 仅加载来自受信任构建的 SPIR-V 1.0 至 1.3。加载器检查 VUI 的接口和指令限制，不提供安全沙箱或完整的 Vulkan 校验。程序包含单个片元入口，默认名为 `main`，使用 `OriginUpperLeft`。位置 0 输入 `vec2`，位置 0 输出线性光、预乘 Alpha 的 `vec4`。透明像素输出全零。禁止使用 `discard`、存储缓冲区或自定义推送常量。
- 所有描述符使用集合 0。绑定 0 由 `effect.glsl` 提供几何信息。绑定 1 是可选的 `std140` 参数块，按含填充的实际大小设置 `params_bytes`，须为 16 的倍数且最大 1024。无参数时省略绑定 1，使用 `effect_params(program, {})`。参数与创建它的程序绑定。
- 从绑定 2 开始连续声明独立的 `sampler2D`，数量等于 `sampler_count`。ABI 1 支持 1 至 4 个输入。需要更多输入时，在包含 `effect.glsl` 前定义 `VUI_EFFECT_ABI 2`，并将 `abi_version` 设为 2，最多 8 个输入。

## WebGPU 程序

为应用直接声明启用了 `webgpu` 的 `vui-render` 依赖并导入 `vui.render.effect`。将上例中的 `load_gain` 换成下方程序，即可复用 `gain_filter` 和 `draw`。WGSL 函数接收归一化坐标，返回线性预乘颜色。输入用 `vui_sample_N(uv)` 采样，参数按 `vec4f` 排列。

```cpp
auto load_gain() {
    return load_wgsl_effect({
        R"wgsl(
fn gain(uv: vec2f) -> vec4f {
    let src = vui_sample_0(uv);
    return vec4f(src.rgb * vui_params[0].x, src.a);
}
)wgsl"_str,
        "gain"_str, { .params_bytes = 16 },
    });
}
```

WebGPU 图层使用 RGBA16F 中间纹理。每条滤镜链最多 `LayerFilter::max_steps` 步。需要玻璃背景时导入 `vui.render.glass` 并用 `make_glass_effect` 构造背景效果。宿主可以用 `vui::host::Window::complete(&feedback)` 在确认队首提交时领取该帧的常驻图像反馈。

## 输入、裁切与精度

`FilterShader::inputs` 按采样器顺序列出图层过滤图中的输入编号。0 是源图层，1 是源 Alpha 生成的 `(0, 0, 0, a)`，2 是第一步结果，3 是第二步结果，以此类推。只能引用前面的结果。最后一步的输出用于合成。比如先将源模糊，再混合原图与模糊结果，第二步的输入写作 `{ 0, 2 }`。GLSL 中的采样器槽位仍是 0 和 1。

自定义步骤保持 `FilterStep::input`、`input2`、`region`、`srgb` 为默认值。用 `LayerPaint::region` 统一指定作用域，光晕等外溢效果应预留边距。归一化坐标以该区域变换后的像素包围盒为基准，未设置时使用整个表面。只绘制与表面相交的部分，裁切不会重新拉伸坐标。

在 Vulkan 中，`vui_effect.output_size.xy` 给出作用域的逻辑宽高。对每个输入槽位使用 `vui_effect_uv(slot, uv)` 转为对应纹理的坐标。`bounds` 给出有效矩形的左上、右下边界。界外返回透明，界内用 `vui_effect_clamp` 限制采样中心，采样偏移以 `vui_effect_texel(slot)` 为一个输入像素。输入纹理可能只覆盖局部区域，直接用输出 UV 采样会发生偏移。

`EffectScale::Half` 只用于随后由自定义步骤采样的中间结果，不能直接传给内置滤镜或作为最后输出。需要时用一个全分辨率自定义步骤进行上采样。`FilterPrecision::Float16` 为源图层与中间结果选择 RGBA16F，允许中间 RGB 超过 1。各内置滤镜仍遵循自身的钳位规则，最终合成目标格式单独指定。CPU 和 Compute 路径不实现此效果链。

## 在 Vulkan 中保留 GPU 纹理

已有一帧 GPU 图像时，使用离屏渲染器的 `canvas::filter_texture`。输入为 `TextureFrame`，输出为同一 Vulkan 设备上的另一个 `TextureViewRef`。输出宽高须与输入一致，单采样并可作为颜色附件，格式为 RGBA8、RGBA8_SRGB 或 RGBA16F。要继续采样，请给输出纹理同时开启 `Sampled`。同一纹理不能同时作为输入和输出。

```cpp
import vui.render;

auto record_gain(vui::gpu::Renderer &renderer, vrento::texture::Submission &work,
                 const vui::TextureFrame &input, const vui::LayerFilter &filter,
                 vrento::texture::TextureViewRef output) {
    return vui::canvas::filter_texture(renderer, work, input, filter, rstd::move(output));
}
```

用 `gpu::NativeTextureFrame::wrap` 将可采样视图连同生产者、帧版本和颜色信息包装成输入。函数将绘制记录在调用方持有的 `Submission` 上，由调用方提交并管理完成时机。处理过程中不向主存复制像素。要将包含其他绘制操作的整帧直接写入外部纹理，可用 `gpu::Renderer::record`，通过 `AttachmentLoad` 选择保留或清除原有内容。

选择 Float16 时，设备需要支持 RGBA16F 附件、混合以及线性采样。应用可在资源准备时调用 `renderer.prepare_effect(program, FilterPrecision::Float16)`。正式渲染时，图层处理会向调用方报告程序、管线和资源错误。输出到 8 位附件前，若需要保留高光细节，请在效果链末端显式压缩高光。
