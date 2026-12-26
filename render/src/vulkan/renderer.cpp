module;
#include <rstd/macro.hpp>
module vui.render;
import :vulkan.renderer;
import vecdraw.render;
import vui;
import vrento;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::gpu {
namespace vk = vrento::vulkan;

namespace {
struct SurfaceAdapter {
    SurfaceHost &host;
    Option<Error> error;
    explicit SurfaceAdapter(SurfaceHost &host) : host(host) {}
    auto create(const vvk::Instance &instance) -> Result<vk::SessionSurface, vk::DeviceSessionError> {
        auto result = host.create_surface(instance);
        if (result.is_err()) {
            error = Some(result.unwrap_err());
            return Err(vk::DeviceSessionError { vk::DeviceSessionStage::Surface, error->result });
        }
        return Ok(result.unwrap());
    }
};
} // namespace
auto Renderer::initialize(SurfaceHost &host, bool validation, bool readback) -> Result<empty, Error> {
    if (!can_initialize())
        return Err(Error { Stage::State });
    auto extensions = host.instance_extensions();
    if (!extensions)
        return Err(extensions.unwrap_err());
    auto instance_extensions = extensions.unwrap();
    instance_extensions.push({ false, "VK_KHR_get_surface_capabilities2"_str });
    instance_extensions.push({ false, "VK_EXT_surface_maintenance1"_str });
    vk::Extension required[] { { true, "VK_KHR_swapchain"_str }, { false, "VK_EXT_swapchain_maintenance1"_str } };
    vk::DeviceSessionOptions options;
    options.instance_extensions = instance_extensions.as_slice();
    options.device_extensions = slice<vk::Extension>::from_array(required);
    options.extent = host.pixel_extent();
    options.swapchain = { true, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (readback ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u), PresentMode::Fifo };
    options.swapchain.preferred_composite_alpha = host.preferred_composite_alpha();
    options.swapchain.enable_present_timing = host.presentation_timing_enabled();
#if __is_target_environment(android)
    options.swapchain.pre_transform = Some(VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR);
#endif
    options.validation = validation;
    SurfaceAdapter adapter(host);
    auto surface = Some(dyn<vk::SessionSurfaceFactory>::from_ref(adapter).as_mut_ref());
    auto created = vk::DeviceSession::create(options, surface, Some(memory_allocator(MemoryKind::VulkanHost)), memory_allocator(MemoryKind::RenderCache));
    if (!created) {
        if (adapter.error)
            return Err(adapter.error.unwrap());
        return Err(rstd::into<Error>(created.unwrap_err()));
    }
    options_ = rstd::move(options.swapchain);
    resize_stats_ = {};
    rstd_try(initialize_target(created.unwrap(), readback, options_));
    return prepare_surface_presentation(host, options.extent, 1'000'000'000);
}

auto Renderer::prepare_surface_presentation(SurfaceHost &host, VkExtent2D requested, Serial timeout_nanoseconds)
    -> Result<empty, Error> {
    const auto session = rstd_try(device_session());
    target_hooks(host.prepare_presentation(session.device().swapchain().composite_alpha()));
    const auto extent = host.pixel_extent();
    if (extent.width != requested.width || extent.height != requested.height)
        return resize_impl(extent, timeout_nanoseconds, {}, true);
    return Ok(empty {});
}

auto Renderer::resize(VkExtent2D extent, Serial timeout_nanoseconds) -> Result<empty, Error> {
    return resize_impl(extent, timeout_nanoseconds);
}
auto Renderer::resize(VkExtent2D extent, PresentMode mode, Serial timeout_nanoseconds) -> Result<empty, Error> {
    return resize_impl(extent, timeout_nanoseconds, Some(mode));
}
auto Renderer::configure_surface(VkExtent2D extent, PresentMode mode, Serial timeout_nanoseconds)
    -> Result<empty, Error> {
    return resize_impl(extent, timeout_nanoseconds, Some(mode), true);
}

auto Renderer::resize_impl(VkExtent2D extent, Serial timeout_nanoseconds, Option<PresentMode> mode, bool reuse_existing)
    -> Result<empty, Error> {
    auto session = rstd_try(device_session());
    if (!windowed() || (mode && unsigned(*mode) > unsigned(PresentMode::FifoRelaxed)))
        return Err(Error { Stage::State });
    VkExtent2D effective {};
    if (extent.width && extent.height) {
        effective = rstd_try(session.surface_extent(extent), Err(rstd::into<Error>(rstd::move(_e))));
        if (!effective.width || !effective.height)
            return Err(Error { Stage::Pending, VK_NOT_READY });
        const auto active = pixel_extent();
        if (reuse_existing && active.width == effective.width && active.height == effective.height &&
            (!mode || *mode == options_.presentation))
            return Ok(empty {});
    }
    const auto wait_start = rstd::time::Instant::now();
    rstd_try(retire_target(effective, timeout_nanoseconds));
    if (mode)
        options_.presentation = *mode;
    if (!effective.width || !effective.height)
        return Ok(empty {});
    resize_stats_.last_wait_nanoseconds = elapsed_nanoseconds(wait_start);
    const auto create_start = rstd::time::Instant::now();
    const auto previous_alpha = session.device().swapchain().composite_alpha();
    auto resized = session.resize_surface(extent, options_);
    resize_stats_.last_create_nanoseconds = elapsed_nanoseconds(create_start);
    if (!resized)
        return Err(rstd::into<Error>(resized.unwrap_err()));
    rstd_try(activate_target(options_, previous_alpha != session.device().swapchain().composite_alpha()));
    ++resize_stats_.recreations;
    return Ok(empty {});
}

auto Renderer::detach_surface(Serial timeout_nanoseconds) -> Result<empty, Error> {
    return detach_target(timeout_nanoseconds);
}

auto Renderer::attach_surface(SurfaceHost &host, Serial timeout_nanoseconds) -> Result<empty, Error> {
    auto session = rstd_try(device_session());
    if (!windowed())
        return Err(Error { Stage::State });
    auto extent = host.pixel_extent();
    if (!extent.width || !extent.height)
        return Err(Error { Stage::State });
    auto extensions = host.instance_extensions();
    if (extensions.is_err())
        return Err(extensions.unwrap_err());
    for (const auto &extension : extensions.unwrap()) {
        if (!extension.required)
            continue;
        bool enabled {};
        for (const auto &name : session.instance_owner().enabled_extensions())
            enabled |= name.as_ref().to_bytes() == extension.name->as_bytes();
        if (!enabled)
            return Err(Error { Stage::Unsupported });
    }
    rstd_try(detach_target(timeout_nanoseconds));
    SurfaceAdapter adapter(host);
    options_.preferred_composite_alpha = host.preferred_composite_alpha();
    options_.enable_present_timing = host.presentation_timing_enabled();
    auto attached = session.attach_surface(dyn<vk::SessionSurfaceFactory>::from_ref(adapter).as_mut_ref(), extent, options_);
    if (!attached) {
        if (adapter.error)
            return Err(adapter.error.unwrap());
        return Err(rstd::into<Error>(attached.unwrap_err()));
    }
    auto sync = activate_target(options_);
    if (!sync) {
        session.detach_surface();
        return sync;
    }
    auto prepared = prepare_surface_presentation(host, extent, timeout_nanoseconds);
    if (!prepared)
        (void)detach_target(timeout_nanoseconds);
    return prepared;
}

auto Renderer::present_mode() const -> Option<PresentMode> {
    if (!target_active())
        return None();
    const auto session = device_session().unwrap();
    switch (session.device().swapchain().presentMode()) {
    case VK_PRESENT_MODE_FIFO_KHR:
        return Some(PresentMode::Fifo);
    case VK_PRESENT_MODE_IMMEDIATE_KHR:
        return Some(PresentMode::Immediate);
    case VK_PRESENT_MODE_MAILBOX_KHR:
        return Some(PresentMode::Mailbox);
    case VK_PRESENT_MODE_FIFO_RELAXED_KHR:
        return Some(PresentMode::FifoRelaxed);
    default:
        return None();
    }
}
auto Renderer::presentation_capabilities() const -> Option<PresentationCapabilities> {
    if (!windowed() || device_lost())
        return None();
    const bool maintenance = device_session().unwrap().device().capabilities().swapchain_maintenance1;
    return Some(PresentationCapabilities { maintenance ? PresentationPath::Maintenance : PresentationPath::Basic,
                                           maintenance ? PresentationRetirement::PresentFence
                                                       : PresentationRetirement::CompatibilityIdle });
}
auto Renderer::surface_resize_stats() const -> SurfaceResizeStats {
    auto stats = resize_stats_;
    if (target_active())
        stats.image_count = Index(device_session().unwrap().device().swapchain().images().len().to_primitive());
    return stats;
}
namespace tex = vrento::texture;

struct Renderer::External {
    vrento::ExSwapchainOwner output;
    Option<vrento::FrameSurfaceCompletionCapability> completion;
    vk::TextureContext context;
    Option<tex::TextureViewRef> target;
    Option<tex::Submission> prepared;
    Option<tex::SubmissionToken> submitted;
    Completion frame {};

    External(vrento::ExSwapchainOwner owner, vk::TextureContext ctx)
        : output(rstd::move(owner)), context(rstd::move(ctx)) {}

    void finish() {
        if (auto pending = completion.take())
            (void)pending->Submit(-1);
        submitted = None();
    }
};

Renderer::Renderer() = default;
Renderer::~Renderer() = default;

auto Renderer::set_output(Option<vrento::ExSwapchainOwner> output) -> Result<empty, Error> {
    if (windowed() || (external_ && ((*external_)->prepared || (*external_)->submitted)))
        return Err(Error { Stage::State });
    if (!output) {
        external_ = None();
        return Ok(empty {});
    }
    auto session = rstd_try(device_session());
    auto context = rstd_try(vk::TextureContext::create(session), Err(Error::texture(Stage::Device, rstd::move(_e))));
    external_ = Some(Box<External>::make(rstd::move(*output), rstd::move(context)));
    return Ok(empty {});
}

auto Renderer::prepare(vecdraw::Frame plan, DrawOptions options) -> Result<empty, Error> {
    if (!external_)
        return Backend::prepare(rstd::move(plan), options);
    auto &out = **external_;
    if (out.prepared || out.submitted)
        return Err(Error { Stage::State });
    auto [width, height] = plan.surface().raster_size();
    if (width < 1 || height < 1)
        return Err(Error { Stage::Unsupported });
    if (!out.target || out.target->texture().description().extent.width != width ||
        out.target->texture().description().extent.height != height) {
        tex::TextureDesc desc;
        desc.extent = { unsigned(width), unsigned(height) };
        desc.format = vrento::TextureFormat::RGBA8_SRGB;
        desc.usage = tex::Usage::ColorAttachment | tex::Usage::Sampled | tex::Usage::TransferSource;
        auto image = rstd_try(out.context.CreateTexture(desc), Err(Error::texture(Stage::Allocation, rstd::move(_e))));
        out.target = Some(rstd_try(out.context.CreateView(image, {}), Err(Error::texture(Stage::Allocation, rstd::move(_e)))));
    }
    auto work = rstd_try(out.context.Begin(), Err(Error::texture(Stage::Record, rstd::move(_e))));
    auto identity = plan.identity();
    rstd_try(Backend::record(work, rstd::move(plan), *out.target, vk::AttachmentLoad::Clear, options));
    out.frame.frame = identity;
    out.prepared = Some(rstd::move(work));
    return Ok(empty {});
}

auto Renderer::submit() -> Result<Serial, Error> {
    if (!external_)
        return Backend::submit();
    auto &out = **external_;
    if (!out.prepared)
        return Err(Error { Stage::State });
    auto leased = out.output->AsSwapchain().acquireRenderTarget();
    if (leased.status == vrento::FrameSurfaceAcquireStatus::Busy || leased.status == vrento::FrameSurfaceAcquireStatus::NotReady)
        return Err(Error { Stage::Acquire, VK_NOT_READY });
    if (leased.status == vrento::FrameSurfaceAcquireStatus::SessionLost)
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    if (!leased.acquired())
        return Err(Error { Stage::Acquire, VK_ERROR_UNKNOWN });
    auto work = out.prepared.take().unwrap();
    const auto &session = out.context.session();
    auto source = rstd_try(vk::native_texture(out.target->texture()), Err(Error::texture(Stage::Record, rstd::move(_e))));
    rstd_try(work.commands()->UseTexture({ *out.target, tex::Access::TransferSource, tex::Stages::Transfer }),
             Err(Error::texture(Stage::Record, rstd::move(_e))));
    auto command = rstd_try(vk::native_recording(work, session), Err(Error::texture(Stage::Record, rstd::move(_e))));
    auto destination = vk::native_access({ tex::Access::TransferDestination, tex::Stages::Transfer });
    destination.queue_family = session.device().graphics_queue().family_index;
    auto owner = rstd::sync::Arc<dyn<rstd::any::Any>>::make(out.output.clone());
    rstd_try(vk::recordAcquire(work, session, leased.lease, rstd::move(owner), destination),
             Err(Error::texture(Stage::Record, rstd::move(_e))));
    // Copy encoded sRGB bytes to the embedder's UNORM image.
    auto extent = out.target->texture().description().extent;
    const auto &image = leased.lease.image;
    VkImageCopy copy {};
    copy.srcSubresource = copy.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    copy.extent = { rstd::min(extent.width, image.extent.width), rstd::min(extent.height, image.extent.height), 1 };
    session.device().handle().Dispatch().vkCmdCopyImage(command, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.handle, destination.layout, 1, &copy);
    rstd_try(vk::recordRelease(work, session, leased.lease), Err(Error::texture(Stage::Record, rstd::move(_e))));
    out.submitted = Some(rstd_try(out.context.Submit(rstd::move(work)), Err(Error::texture(Stage::Submit, rstd::move(_e)))));
    out.completion = Some(rstd::move(leased.completion));
    return Ok(++out.frame.submission);
}

auto Renderer::poll() -> Result<Option<Completion>, Error> {
    if (!external_)
        return Backend::poll();
    auto &out = **external_;
    if (out.prepared || !out.frame.submission)
        return Err(Error { Stage::State });
    if (out.submitted) {
        rstd_try(out.context.Poll(), Err(Error::texture(Stage::Submit, rstd::move(_e))));
        if (out.context.hasPendingSubmissions())
            return Ok(None<Completion>());
        out.finish();
    }
    return Ok(Some(Completion(out.frame)));
}

auto Renderer::wait(Serial timeout_nanoseconds) -> Result<Completion, Error> {
    if (!external_)
        return Backend::wait(timeout_nanoseconds);
    auto &out = **external_;
    if (out.prepared || !out.frame.submission)
        return Err(Error { Stage::State });
    if (out.submitted) {
        rstd_try(out.context.wait(*out.submitted, timeout_nanoseconds),
                 Err(Error::texture(_e.native == VK_TIMEOUT ? Stage::Timeout : Stage::Submit, rstd::move(_e))));
        out.finish();
    }
    return Ok(Completion(out.frame));
}

auto Renderer::readback() -> Result<Pixels, Error> {
    if (!external_)
        return Backend::readback();
    auto &out = **external_;
    if (!out.frame.submission || out.submitted || out.prepared)
        return Err(Error { Stage::State });
    auto reader = rstd_try(vk::TextureReader::create(out.context.session()), Err(Error::texture(Stage::Readback, rstd::move(_e))));
    auto pixels = rstd_try(reader.readback(*out.target), Err(Error::texture(Stage::Readback, rstd::move(_e))));
    auto bytes = rstd_try(pixels.bytes(), Err(Error::texture(Stage::Readback, rstd::move(_e))));
    return Ok(Pixels { pixels.width(), pixels.height(), rstd::move(bytes) });
}

auto Renderer::shutdown(Serial timeout_nanoseconds) -> Result<empty, Error> {
    if (external_ && (*external_)->submitted)
        rstd_try(wait(timeout_nanoseconds));
    external_ = None();
    return Backend::shutdown(timeout_nanoseconds);
}

auto Renderer::discard_prepared(Serial timeout_nanoseconds) -> Result<empty, Error> {
    if (external_) {
        if (!(*external_)->prepared)
            return Err(Error { Stage::State });
        (*external_)->prepared = None();
        return Ok(empty {});
    }
    auto discarded = Backend::discard_prepared(timeout_nanoseconds);
    if (!discarded && discarded.as_ref().unwrap_err().stage == Stage::Surface &&
        discarded.as_ref().unwrap_err().result == VK_ERROR_OUT_OF_DATE_KHR)
        return resize_impl(pixel_extent(), timeout_nanoseconds);
    return discarded;
}
}
