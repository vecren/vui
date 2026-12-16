module;
#include <rstd/macro.hpp>
module vui.render:webgpu.passes;
import :common.layers;
import :common.batch;
import :common.stats;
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
    auto match(const Material &other) const -> detail::BatchMatch {
        if (kind != other.kind || blend != other.blend || id() != other.id())
            return { .pipeline = false };
        if (samples.len() != other.samples.len())
            return { .textures = false };
        bool samplers = true;
        for (usize i {}; i < samples.len(); ++i) {
            const auto &a = samples[i], &b = other.samples[i];
            if (a.slot != b.slot)
                return { .textures = false };
            samplers &= a.sampling == b.sampling && a.options == b.options;
        }
        return { .samplers = samplers };
    }
    auto operator==(const Material &other) const -> bool {
        return match(other).reason() == detail::BatchBreak::None;
    }
};
struct Batch {
    usize material;
    u32 first, count;
    detail::BatchBreak change;
};
struct DrawList {
    Vec<Batch> batches;
    Option<detail::layers::Region> damage;

    void record_batches(DrawStats &stats) const {
        for (const auto &batch : batches) {
            const auto count = batch.count.to_primitive();
            stats.items += count;
            detail::record_batch(stats, batch.change, count);
        }
    }
};
struct Layer {
    PixelSize extent;
    Vec<Material> materials;
    DrawList draws;
    Option<Arc<wg::Texture>> target;
    bool reused {};

    void add(Material material, u32 first, u32 count = 1_u32) {
        if (count == u32 {})
            return;
        auto &batches = draws.batches;
        auto *last = batches.is_empty() ? nullptr : &batches[batches.len() - usize(1)];
        const auto change = detail::extend_batch(last, first, count, true, [&](const Batch &batch) {
            return materials[batch.material].match(material);
        });
        if (change == detail::BatchBreak::None)
            return;
        usize slot {};
        while (slot < materials.len() && !(materials[slot] == material))
            ++slot;
        if (slot == materials.len())
            materials.push(rstd::move(material));
        batches.push({ slot, first, count, change });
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
    bool partial {};
};
struct PreparedMaterial {
    wg::Pipeline pipeline;
    GPUBindGroup group;
    bool present;
};
struct UiPrepared {
    Vec<PreparedMaterial> materials;
    Arc<DrawList> draws;
    Option<wg::Pipeline> clear;

    auto Record(wg::GraphRecordContext &context) const -> Result<empty, JsError> {
        if (!context.render)
            return Err(wg::error("Vui requires a render pass"_str));
        const auto &encoder = *context.render;
        if (const auto &dirty = draws->damage) {
            // The attachment is loaded. Erase only the damaged region before replaying its contributors.
            rstd_try(encoder.set_scissor_rect(u32(dirty->x), u32(dirty->y), u32(dirty->width), u32(dirty->height)));
            rstd_try(encoder.set_pipeline(clear->handle()));
            rstd_try(encoder.draw(3_u32, 1_u32, u32 {}, u32 {}));
        }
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
    Option<wg::Pipeline> clear;
    auto Instantiate(const wg::GraphPrepareContext &context, Arc<FrameData> frame) const -> wg::PassResult {
        Vec<PreparedMaterial> prepared;
        for (const auto &mat : materials)
            prepared.push({ mat.pipeline, rstd_try(context.group(mat.pipeline, mat.group)), mat.present });
        return Ok(wg::PassHandle::make(UiPrepared { rstd::move(prepared), rstd::move(frame), clear.clone() }));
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
    Option<wg::Pipeline> clear;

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
        if (desc.partial) {
            if (!clear) {
                auto source = String::make(fullscreen_vertex);
                source.push_str("@fragment fn fs_main() -> @location(0) vec4f { return vec4f(0.0); }"_str);
                clear = Some(rstd_try(wg::Pipeline::create(context.session, { .shader = source.as_str(), .format = scene_format, .vertex_entry = "vs_present"_str })));
            }
            pass.clear = clear.clone();
        }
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
        Option<Arc<wg::Texture>> target;
        bool reused, partial;
    };
    wg::CompiledGraph graph;
    ContentRef items;
    Option<ContentRef> masks, constants;
    Vec<Option<ContentRef>> images;
    Vec<Node> nodes;

    auto matches(slice<Layer> frame, usize image_count) const -> bool {
        if (nodes.len() != frame.len() || images.len() != image_count)
            return false;
        for (usize i {}; i < nodes.len(); ++i) {
            const auto &node = nodes[i];
            const auto &layer = frame[i];
            if (node.extent != layer.extent || node.reused != layer.reused ||
                node.partial != layer.draws.damage.is_some() || node.target.is_some() != layer.target.is_some() ||
                (node.target && !Arc<wg::Texture>::ptr_eq(*node.target, *layer.target)) ||
                node.materials.as_slice() != layer.materials.as_slice())
                return false;
        }
        return true;
    }

    static auto compile(wg::Renderer &backend, Serial id, Vec<Layer> &frame, usize image_count) -> Result<UiGraph, JsError> {
        wg::GraphBuilder builder(id);
        Vec<Node> nodes;
        Vec<ContentRef> outputs;
        Vec<Option<ContentRef>> images;
        images.resize_with(image_count, [] {
            return Option<ContentRef> {};
        });
        auto items = rstd_try(builder.external_buffer(224_u64), Err(wg::graph_error(_e)));
        Option<ContentRef> masks, constants;
        for (usize i {}; i < frame.len(); ++i) {
            auto &layer = frame[i];
            const bool present = i + usize(1) == frame.len();
            auto size = layer.extent;
            auto target = rstd_try(present ? builder.surface() : layer.target ? builder.texture(**layer.target)
                                                                              : builder.color({ u32(size.width), u32(size.height), scene_format }),
                                   Err(wg::graph_error(_e)));
            Node node { {}, size, {}, layer.target.clone(), layer.reused, layer.draws.damage.is_some() };
            if (layer.reused) {
                outputs.push(rstd::move(target));
                nodes.push(rstd::move(node));
                continue;
            }
            wg::PassSpec spec;
            spec.colors.push({ rstd::move(target), node.partial ? GPULoadOp::Load : GPULoadOp::Clear });
            UiDrawPassDesc desc;
            desc.partial = node.partial;
            bool has_constants {};
            Vec<ImageSlot> slots;
            if (!layer.materials.is_empty()) {
                spec.reads.push(items.clone());
                if (!present) {
                    if (!masks)
                        masks = Some(rstd_try(builder.external_buffer(4_u64), Err(wg::graph_error(_e))));
                    spec.reads.push(masks->clone());
                }
            }
            for (const auto &mat : layer.materials) {
                MaterialDesc input { mat.kind, mat.blend, mat.program.clone() };
                input.buffers.push({ items, 0_u32 });
                if (!present)
                    input.buffers.push({ *masks, 1_u32 });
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
                    if (slot.index >= (slot.external ? images.len() : outputs.len()))
                        return Err(wg::error("Invalid Vui image dependency"_str));
                    // An upload can satisfy a residency request even when the draw was culled.
                    if (slot.external && !images[slot.index])
                        images[slot.index] = Some(rstd_try(builder.external_image(), Err(wg::graph_error(_e))));
                    const auto &resource = slot.external ? *images[slot.index] : outputs[slot.index];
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
            node.id = pass.id;
            node.materials = rstd::move(layer.materials);
            nodes.push(rstd::move(node));
        }
        auto compiled = rstd_try(backend.compile(rstd::move(builder)));
        return Ok(UiGraph { rstd::move(compiled), rstd::move(items), rstd::move(masks), rstd::move(constants), rstd::move(images), rstd::move(nodes) });
    }
};
}
