module;
#include <rstd/macro.hpp>
export module vui.render:webgpu.renderer;
import :webgpu.passes;
import :webgpu.scene;
import :webgpu.geometry;
import :webgpu.text;
export import :webgpu.textures;
import vui;
import vrento;
import wasmto;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace wasmto::web;
using wasmto::JsError;

namespace vui::gpu {
template <class T>
auto bytes_of(slice<T> values) -> slice<byte> {
    return slice<byte>::from_raw_parts(reinterpret_cast<const byte *>(values.as_raw_ptr()),
                                       values.len() * usize(sizeof(T)));
}
}

export namespace vui::gpu {
namespace wg = vrento::webgpu;

class Renderer {
    wg::Renderer backend_;
    Option<UiGraph> graph_;
    wg::StreamBuffer items_ { GPUBufferUsage::STORAGE };
    wg::StreamBuffer masks_ { GPUBufferUsage::STORAGE };
    wg::StreamBuffer constants_ { GPUBufferUsage::STORAGE };
    TextRasterizer text_;
    Geometry geometry_;
    Textures textures_;
    Vec<ImageResidentResult> residents_;

    explicit Renderer(wg::Renderer backend) : backend_(rstd::move(backend)) {}

    auto submit(const UiGraph &graph, FrameEncoder &frame) -> Result<wg::Submission, JsError> {
        const auto &device = backend_.session();
        Vec<wg::FrameBuffer> buffers;
        buffers.push({ graph.items, rstd_try(items_.upload(device, bytes_of(frame.items.as_slice()))) });
        buffers.push({ graph.masks, rstd_try(masks_.upload(device, geometry_.data(), geometry_.unchanged())) });
        geometry_.uploaded();
        if (graph.constants)
            buffers.push({ *graph.constants, rstd_try(constants_.upload(device, bytes_of(frame.constants.as_slice()))) });
        Vec<wg::FrameImage> images;
        const auto views = textures_.views();
        for (usize i {}; i < views.len(); ++i)
            images.push({ graph.images[i], views[i] });
        Vec<wg::PassFrameBinding> inputs;
        for (usize i {}; i < frame.layers.len(); ++i)
            inputs.push(rstd_try(graph.graph.frame<UiDrawPass>(graph.nodes[i].id, 1, rstd::move(frame.layers[i].draws))));
        return backend_.submit(graph.graph, inputs.as_slice(), buffers.as_slice(), images.as_slice());
    }

  public:
    static auto create(GPU gpu, GPUDevice device, GPUCanvasContext context, usize capacity = usize(1))
        -> Result<Renderer, JsError> {
        auto format = rstd_try(gpu.get_preferred_canvas_format());
        auto backend = rstd_try(wg::Renderer::create(rstd::move(device), rstd::move(context), format, GPUCanvasAlphaMode::Premultiplied, capacity));
        rstd_try(backend.bind<UiDrawPassDesc>(UiPassFactory { format }));
        return Ok(Renderer(rstd::move(backend)));
    }

    auto ready() const -> bool { return backend_.ready() && textures_.ready(); }

    auto draw(const FramePlan &plan) -> Result<wg::Submission, JsError> {
        if (!ready())
            return Err(wg::error("Vui renderer is closed or busy"_str));
        const auto surface = plan.surface();
        const auto size = surface.logical_size;
        if (plan.pass_count() == usize() || size.width <= 0 || size.height <= 0 || !surface.pixel_size)
            return Err(wg::error("Invalid WebGPU surface"_str));
        const auto pixels = *surface.pixel_size;
        FrameEncoder frame { backend_.session(), geometry_, text_, textures_, residents_, size, pixels, pixels.width / size.width, pixels.height / size.height };
        rstd_try(frame.encode(plan));
        const auto count = textures_.views().len();
        if (!graph_ || !graph_->matches(frame.layers.as_slice(), count))
            graph_ = Some(rstd_try(UiGraph::compile(backend_, plan.identity().id, frame.layers, count)));
        auto ticket = rstd_try(submit(*graph_, frame));
        textures_.submitted(ticket);
        return Ok(rstd::move(ticket));
    }
    auto take_resident_image_results() -> Vec<ImageResidentResult> {
        return rstd::exchange(residents_, Vec<ImageResidentResult> {});
    }
    auto complete(const wg::Submission &ticket) -> Result<empty, JsError> {
        rstd_try(backend_.complete(ticket));
        return textures_.complete(ticket);
    }
    auto close(bool lost) -> Result<empty, JsError> {
        if (!lost && textures_.busy())
            return Err(wg::error("Vui renderer is busy"_str));
        if (!lost && backend_.ready()) {
            rstd_try(items_.close());
            rstd_try(masks_.close());
            rstd_try(constants_.close());
        }
        rstd_try(backend_.close(lost));
        graph_ = None();
        return textures_.close(lost);
    }
};
}
