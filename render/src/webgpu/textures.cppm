module;
#include <rstd/macro.hpp>
export module vui.render:webgpu.textures;
import :common.image;
import :webgpu.passes;
import vui;
import vui.image_upload;
import vrento;
import wasmto;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace wasmto::web;
using wasmto::JsError;

export namespace vui::gpu {
class WebGPUTextureFrame {
    GPUDevice device_;
    GPUTextureView view_;
    TextureFrameInfo info_;

    WebGPUTextureFrame(GPUDevice device, GPUTextureView view, TextureFrameInfo info)
        : device_(rstd::move(device)), view_(rstd::move(view)), info_(info) {}

  public:
    auto device() const -> const GPUDevice & { return device_; }
    auto view() const -> const GPUTextureView & { return view_; }
    auto info() const -> TextureFrameInfo { return info_; }
    auto concurrent_read() const -> bool { return false; }

    static auto get(const TextureFrame &frame [[clang::lifetimebound]]) -> const WebGPUTextureFrame * {
        return frame.resource_as<WebGPUTextureFrame>();
    }

    // A view is opaque to WebGPU. The producer supplies its creating device, format and extent.
    static auto wrap(GPUDevice device, GPUTextureView view, TextureFrameInfo info) -> Result<TextureFrame, ContentError> {
        if (!device.value().is_object() || !view.value().is_object())
            return Err(ContentError::InvalidValue);
        return TextureFrame::from_resource(WebGPUTextureFrame(rstd::move(device), rstd::move(view), info));
    }
};
} // namespace vui::gpu

namespace vui::gpu {
namespace wg = vrento::webgpu;

struct TextureInput {
    ImageSlot slot {};
    detail::TextureMapping mapping;
    ImageTextureOptions options {};
};

class Textures {
    struct Entry {
        ImageResidentRef source;
        wg::Texture texture;
        Serial uploaded_bytes {};
        Serial frame {};
        usize slot {};
    };

    struct Cache {
        rstd::collections::LruMap<Serial, Entry> entries;
        Serial bytes {};

        auto get(Serial id) -> Option<mut_ref<Entry>> {
            if (!entries.touch(id))
                return None();
            return entries.peek_mut(id);
        }

        void insert(Entry entry) {
            const auto id = entry.source.id();
            bytes += entry.uploaded_bytes;
            entries.insert(id, rstd::move(entry));
        }

        auto take(Serial id) -> Option<Entry> {
            auto entry = entries.remove(id);
            if (entry)
                bytes -= entry->uploaded_bytes;
            return entry;
        }

        auto trim(Serial limit, usize count, Serial completed) -> Result<empty, JsError> {
            auto remaining = entries.len();
            if (bytes <= limit && remaining <= count)
                return Ok(empty {});
            Option<JsError> error;
            entries.retain([&](Serial, const Entry &entry) {
                if (error || entry.frame > completed || (bytes <= limit && remaining <= count))
                    return true;
                auto released = entry.texture.destroy();
                if (released.is_err()) {
                    error = Some(rstd::move(released).unwrap_err());
                    return true;
                }
                bytes -= entry.uploaded_bytes;
                --remaining;
                return false;
            });
            if (error)
                return Err(error.take().unwrap());
            return Ok(empty {});
        }

        auto close(bool lost) -> Result<empty, JsError> {
            if (!lost)
                return trim(0, {}, ~Serial {});
            entries.clear();
            bytes = 0;
            return Ok(empty {});
        }
    };

    struct Pending {
        wg::Submission ticket;
        Serial frame;
        Vec<TextureFrame> external;
    };

    Vec<Pending> pending_;
    Cache retained_, recent_;
    Vec<GPUTextureView> views_;
    Vec<TextureFrame> frames_;
    Serial frame_ {};

    auto lookup(Serial id, bool retain) -> Option<mut_ref<Entry>> {
        if (auto entry = retained_.get(id))
            return entry;
        if (!retain)
            return recent_.get(id);
        if (auto entry = recent_.take(id)) {
            retained_.insert(rstd::move(entry).unwrap());
            return retained_.get(id);
        }
        return None();
    }

    auto bind(Entry &entry) -> TextureInput {
        if (entry.frame != frame_) {
            entry.frame = frame_;
            entry.slot = views_.len();
            views_.push(GPUTextureView(entry.texture.view()));
        }
        const auto &image = entry.source;
        return { { entry.slot, true }, { image.width(), image.height() }, image.texture_options() };
    }

    static auto upload(const wg::DeviceSession &session, const ImageData &image, const wg::Texture &texture)
        -> Result<Serial, JsError> {
        Serial uploaded {};
        for (Index mip {}; mip < image.mip_count(); ++mip) {
            const auto level = rstd_try(image_upload::premultiply_srgb(image, mip),
                                        Err(wg::error("Failed to prepare WebGPU image pixels"_str)));
            const auto bytes = level.pixels.as_slice();
            const auto pixels = slice<byte>::from_raw_parts(reinterpret_cast<const byte *>(bytes.as_raw_ptr()), bytes.len());
            rstd_try(texture.upload(session, pixels, u32(level.width * 4), { u32(mip) }));
            uploaded += pixels.len().to_primitive();
        }
        return Ok(uploaded);
    }

  public:
    void begin() {
        ++frame_;
        views_.clear();
        frames_.clear();
    }

    auto image(const wg::DeviceSession &session, const ImageData &image) -> Result<TextureInput, JsError> {
        if (!image.valid())
            return Err(wg::error("Invalid WebGPU image"_str));
        const auto source = image.resident_ref();
        if (auto cached = lookup(source.id(), image.retain_on_gpu())) {
            auto &entry = **cached;
            if (entry.source != source || !entry.texture.belongs_to(session))
                return Err(wg::error("WebGPU image cache mismatch"_str));
            return Ok(bind(entry));
        }
        auto texture = rstd_try(wg::Texture::create(session, {
            u32(source.width()), u32(source.height()), GPUTextureFormat::Rgba8unorm_srgb, 1_u32,
            GPUTextureUsage::COPY_DST | GPUTextureUsage::TEXTURE_BINDING, u32(image.mip_count()) }));
        auto result = upload(session, image, texture);
        if (result.is_err()) {
            (void)texture.destroy();
            return Err(rstd::move(result).unwrap_err());
        }
        Entry entry { source, rstd::move(texture), result.unwrap() };
        auto input = bind(entry);
        (image.retain_on_gpu() ? retained_ : recent_).insert(rstd::move(entry));
        return Ok(rstd::move(input));
    }

    auto resident(const ImageResidentRef &source) -> Result<TextureInput, JsError> {
        if (auto cached = lookup(source.id(), false); cached && (**cached).source == source)
            return Ok(bind(**cached));
        return Ok(TextureInput {});
    }

    auto external(const wg::DeviceSession &session, const TextureFrame &frame) -> Result<TextureInput, JsError> {
        const auto *resource = WebGPUTextureFrame::get(frame);
        if (!resource || !session.same(resource->device()))
            return Err(wg::error("Expected a WebGPU texture view from the rendering device"_str));
        const auto &view = resource->view();
        usize slot {};
        while (slot < views_.len() && !views_[slot].value().same_value(view.value()))
            ++slot;
        if (slot == views_.len())
            views_.push(GPUTextureView(view));
        frames_.push(TextureFrame(frame));
        return Ok(TextureInput { { slot, true }, detail::TextureMapping::from(frame.info()) });
    }

    auto views() const -> slice<GPUTextureView> { return views_.as_slice(); }

    auto busy() const -> bool { return !pending_.is_empty(); }

    auto ready() const -> bool {
        for (const auto &entry : pending_)
            if (!entry.external.is_empty())
                return false;
        return true;
    }

    void submitted(const wg::Submission &ticket) {
        pending_.push({ ticket, frame_, rstd::exchange(frames_, Vec<TextureFrame> {}) });
        views_.clear();
    }

    auto complete(const wg::Submission &ticket) -> Result<empty, JsError> {
        pending_.retain([&](const Pending &entry) { return !entry.ticket.same(ticket); });
        const auto completed = busy() ? pending_[usize {}].frame - 1 : frame_;
        rstd_try(recent_.trim(32 * 1024 * 1024, usize(1024), completed));
        return retained_.trim(128 * 1024 * 1024, usize(2048), completed);
    }

    auto close(bool lost) -> Result<empty, JsError> {
        views_.clear();
        frames_.clear();
        pending_.clear();
        rstd_try(recent_.close(lost));
        return retained_.close(lost);
    }
};
} // namespace vui::gpu
