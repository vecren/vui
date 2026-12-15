module;
#include <rstd/macro.hpp>
module vui.render:webgpu.passes;
import :webgpu.shaders;
import vui;
import vrento;
import wasmto;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace wasmto::web;
using wasmto::JsError;
namespace wg = vrento::webgpu;

namespace vui::gpu {
using vrento::pass::ContentRef;
using rstd::sync::Arc;
constexpr auto scene_format = GPUTextureFormat::Rgba16float;

struct ImageSlot {
    usize index;
    bool external {};
    auto operator==(const ImageSlot &) const -> bool = default;
};
struct Sample {
    ImageSlot slot;
    ImageSampling sampling { ImageSampling::Linear };
    ImageTextureOptions options {};
    auto operator==(const Sample &) const -> bool = default;
};
struct Material {
    Shader kind;
    ImageBlend blend { ImageBlend::SourceOver };
    Option<EffectProgram> program;
    Vec<Sample> samples;

    auto constants() const -> bool { return kind == Shader::Shape || program.is_some(); }
    auto id() const -> Serial { return program ? program->id() : 0; }
    auto operator==(const Material &other) const -> bool {
        return kind == other.kind && blend == other.blend && id() == other.id() &&
               samples.as_slice() == other.samples.as_slice();
    }
};
struct Batch {
    usize material;
    u32 first, count;
};
struct DrawList {
    Vec<Batch> batches;
};
struct Layer {
    PixelSize extent;
    Vec<Material> materials;
    DrawList draws;

    void add(Material material, u32 index) {
        auto &batches = draws.batches;
        if (!batches.is_empty()) {
            auto &last = batches[batches.len() - usize(1)];
            if (last.first + last.count == index && materials[last.material] == material) {
                ++last.count;
                return;
            }
        }
        usize slot {};
        while (slot < materials.len() && !(materials[slot] == material))
            ++slot;
        if (slot == materials.len())
            materials.push(rstd::move(material));
        batches.push({ slot, index, 1_u32 });
    }
};

struct MaterialDesc {
    Shader kind;
    ImageBlend blend;
    Option<EffectProgram> program;
    Vec<wg::BufferBinding> buffers;
    Vec<ContentRef> images;
    Vec<Sample> samples;
};
struct UiDrawPassDesc {
    Vec<MaterialDesc> materials;
};
struct PreparedMaterial {
    wg::Pipeline pipeline;
    GPUBindGroup group;
    bool present;
};
struct UiPrepared {
    Vec<PreparedMaterial> materials;
    Arc<DrawList> draws;

    auto Record(wg::GraphRecordContext &context) const -> Result<empty, JsError> {
        if (!context.render)
            return Err(wg::error("Vui requires a render pass"_str));
        const auto &encoder = *context.render;
        for (const auto &batch : draws->batches) {
            const auto &item = materials[batch.material];
            rstd_try(encoder.set_pipeline(item.pipeline.handle()));
            rstd_try(encoder.set_bind_group(0_u32, Some(GPUBindGroup(item.group))));
            rstd_try(encoder.draw(item.present ? 3_u32 : 6_u32, batch.count, 0_u32, batch.first));
        }
        return Ok(empty {});
    }
};

struct UiDrawPass {
    using FrameData = DrawList;
    struct CompiledMaterial {
        wg::Pipeline pipeline;
        wg::BindGroup group;
        bool present;
    };
    Vec<CompiledMaterial> materials;
    auto Instantiate(const wg::GraphPrepareContext &context, Arc<FrameData> frame) const -> wg::PassResult {
        Vec<PreparedMaterial> prepared;
        for (const auto &mat : materials)
            prepared.push({ mat.pipeline, rstd_try(context.group(mat.pipeline, mat.group)), mat.present });
        return Ok(wg::PassHandle::make(UiPrepared { rstd::move(prepared), rstd::move(frame) }));
    }
};

struct UiPassFactory {
    using Pass = UiDrawPass;
    struct CachedPipeline {
        Shader kind;
        ImageBlend blend;
        Serial id;
        wg::Pipeline pipeline;
    };
    struct CachedSampler {
        ImageSampling sampling;
        ImageTextureOptions options;
        GPUSampler sampler;
    };
    GPUTextureFormat surface;
    Vec<CachedPipeline> pipelines;
    Vec<CachedSampler> samplers;

    static auto address(ImageWrap wrap) -> GPUAddressMode {
        return wrap == ImageWrap::Mirror ? GPUAddressMode::Mirror_repeat : wrap == ImageWrap::Repeat ? GPUAddressMode::Repeat
                                                                                                     : GPUAddressMode::Clamp_to_edge;
    }
    auto sampler(const wg::DeviceSession &device, const Sample &sample) -> Result<GPUSampler, JsError> {
        auto options = sample.options;
        options.mip_bias = 0;
        for (const auto &entry : samplers)
            if (entry.sampling == sample.sampling && entry.options == options)
                return Ok(GPUSampler(entry.sampler));
        GPUSamplerDescriptor desc;
        const auto linear = sample.sampling == ImageSampling::Linear;
        const auto mode = linear ? GPUFilterMode::Linear : GPUFilterMode::Nearest;
        desc.min_filter(mode).mag_filter(mode);
        desc.address_mode_u(address(options.wrap_u)).address_mode_v(address(options.wrap_v));
        if (options.mipmaps == ImageMipmapSampling::None)
            desc.lod_max_clamp(f32 {});
        if (options.mipmaps == ImageMipmapSampling::Linear) {
            desc.mipmap_filter(GPUMipmapFilterMode::Linear);
            if (linear)
                desc.max_anisotropy(u32(Index(rstd::min(16., options.max_anisotropy))));
        }
        auto created = rstd_try(device.device().create_sampler(desc));
        samplers.push({ sample.sampling, options, created });
        return Ok(rstd::move(created));
    }

    auto pipeline(const wg::DeviceSession &device, const MaterialDesc &mat) -> Result<wg::Pipeline, JsError> {
        const auto id = mat.program ? mat.program->id() : Serial {};
        for (const auto &entry : pipelines)
            if (entry.kind == mat.kind && entry.id == id && entry.blend == mat.blend)
                return Ok(wg::Pipeline(entry.pipeline));
        const bool present = mat.kind == Shader::Present;
        auto source = shader_source(mat.kind, mat.program);
        wg::Program program { .shader = source.as_str(), .format = present ? surface : scene_format };
        if (present)
            program.vertex_entry = "vs_present"_str;
        else if (mat.blend == ImageBlend::SourceOver)
            program.source_over = mat.kind != Shader::Filter && mat.kind != Shader::Replace && mat.kind != Shader::BackdropBlur;
        else {
            GPUBlendComponent rgb, alpha;
            rgb.src_factor(GPUBlendFactor::One).dst_factor(GPUBlendFactor::One);
            alpha.src_factor(mat.blend == ImageBlend::Plus ? GPUBlendFactor::One : GPUBlendFactor::Src_alpha)
                .dst_factor(GPUBlendFactor::One);
            GPUBlendState blend;
            blend.color(rstd::move(rgb)).alpha(rstd::move(alpha));
            GPUColorTargetState target;
            target.format(scene_format).blend(rstd::move(blend)).write_mask(mat.blend == ImageBlend::AdditiveRgb ? 7_u32 : 15_u32);
            program.targets.push(rstd::move(target));
        }
        auto created = rstd_try(wg::Pipeline::create(device, rstd::move(program)));
        if (pipelines.len() >= usize(128))
            pipelines.remove(usize {});
        pipelines.push({ mat.kind, mat.blend, id, created });
        return Ok(rstd::move(created));
    }

    auto Compile(const UiDrawPassDesc &desc, const wg::PassExecutionInfo &, const wg::PassCompileContext &context)
        -> wg::PassResult {
        Pass pass;
        for (const auto &mat : desc.materials) {
            auto shader = rstd_try(pipeline(context.session, mat));
            if (!context.signature.accepts(shader))
                return Err(wg::error("Incompatible Vui render attachment"_str));
            wg::BindGroup group;
            group.buffers = mat.buffers.clone();
            for (usize i {}; i < mat.samples.len(); ++i) {
                auto binding = 3_u32 + 2_u32 * i.as_cast<u32>();
                group.samples.push({ mat.images[i], rstd_try(sampler(context.session, mat.samples[i])), binding, binding + 1_u32 });
            }
            pass.materials.push({ rstd::move(shader), rstd::move(group), mat.kind == Shader::Present });
        }
        return Ok(wg::PassHandle::make(rstd::move(pass)));
    }
};

struct UiGraph {
    struct Node {
        vrento::fg::PassId id;
        PixelSize extent;
        Vec<Material> materials;
    };
    wg::CompiledGraph graph;
    ContentRef items, masks;
    Option<ContentRef> constants;
    Vec<ContentRef> images;
    Vec<Node> nodes;

    auto matches(slice<Layer> frame, usize image_count) const -> bool {
        if (nodes.len() != frame.len() || images.len() != image_count)
            return false;
        for (usize i {}; i < nodes.len(); ++i)
            if (nodes[i].extent != frame[i].extent ||
                nodes[i].materials.as_slice() != frame[i].materials.as_slice())
                return false;
        return true;
    }

    static auto compile(wg::Renderer &backend, Serial id, Vec<Layer> &frame, usize image_count) -> Result<UiGraph, JsError> {
        wg::GraphBuilder builder(id);
        Vec<Node> nodes;
        Vec<ContentRef> outputs, images;
        for (usize i {}; i < image_count; ++i)
            images.push(rstd_try(builder.external_image(), Err(wg::graph_error(_e))));
        auto items = rstd_try(builder.external_buffer(224_u64), Err(wg::graph_error(_e)));
        auto masks = rstd_try(builder.external_buffer(4_u64), Err(wg::graph_error(_e)));
        Option<ContentRef> constants;
        for (usize i {}; i < frame.len(); ++i) {
            auto &layer = frame[i];
            const bool present = i + usize(1) == frame.len();
            auto size = layer.extent;
            auto target = rstd_try(present ? builder.surface() : builder.color({ u32(size.width), u32(size.height), scene_format }), Err(wg::graph_error(_e)));
            wg::PassSpec spec;
            spec.colors.push({ rstd::move(target) });
            UiDrawPassDesc desc;
            bool has_constants {};
            Vec<ImageSlot> slots;
            if (!layer.materials.is_empty()) {
                spec.reads.push(items.clone());
                if (!present)
                    spec.reads.push(masks.clone());
            }
            for (const auto &mat : layer.materials) {
                MaterialDesc input { mat.kind, mat.blend, mat.program.clone() };
                input.buffers.push({ items, 0_u32 });
                if (!present)
                    input.buffers.push({ masks, 1_u32 });
                if (mat.constants()) {
                    if (!constants)
                        constants = Some(rstd_try(builder.external_buffer(16_u64), Err(wg::graph_error(_e))));
                    if (!has_constants)
                        spec.reads.push(constants->clone());
                    has_constants = true;
                    input.buffers.push({ *constants, 2_u32 });
                }
                for (const auto &sample : mat.samples) {
                    const auto slot = sample.slot;
                    const auto &resources = slot.external ? images : outputs;
                    if (slot.index >= resources.len())
                        return Err(wg::error("Invalid Vui image dependency"_str));
                    const auto &resource = resources[slot.index];
                    bool seen {};
                    for (auto previous : slots)
                        seen |= slot == previous;
                    if (!seen) {
                        spec.reads.push(resource.clone());
                        slots.push(ImageSlot(slot));
                    }
                    input.images.push(resource.clone());
                    input.samples.push(Sample(sample));
                }
                desc.materials.push(rstd::move(input));
            }
            auto pass = rstd_try(builder.add(rstd::move(spec), rstd::move(desc)), Err(wg::graph_error(_e)));
            outputs.push(rstd::move(pass.colors[usize()]));
            nodes.push({ pass.id, size, rstd::move(layer.materials) });
        }
        auto compiled = rstd_try(backend.compile(rstd::move(builder)));
        return Ok(UiGraph { rstd::move(compiled), rstd::move(items), rstd::move(masks), rstd::move(constants), rstd::move(images), rstd::move(nodes) });
    }
};
}
