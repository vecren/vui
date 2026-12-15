module;
#include <rstd/macro.hpp>
module vui.render;
import :vulkan.frame_resources;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::gpu::detail {
auto FrameBuffer::graph_binding(const vk::DeviceSession &session) -> rstd::sync::Arc<dyn<vk::GraphBinding>> {
    if (!binding)
        binding = Some(rstd::sync::Arc<dyn<vk::GraphBinding>>::make_in(memory_allocator(MemoryKind::RenderCache),
                                                                       vk::GraphHostBufferBinding { session, buffer.clone(), capacity }));
    return binding->clone();
}

auto FrameResources::can_cache(Serial bytes) const -> bool {
    return stats.cached_entries < limits.max_cached_entries &&
           fits(stats.cached_buffer_bytes, stats.cached_target_bytes, limits.max_cached_bytes) &&
           fits(bytes, stats.cached_target_bytes + stats.cached_buffer_bytes, limits.max_cached_bytes);
}

auto FrameResources::can_cache_target(const Target &target) const -> bool {
    if (target.use == TargetUse::Transient)
        return frame_index - target.last_used_frame <= 2;
    return target.use != TargetUse::WindowSized ||
           (target.extent.width == window_extent.width && target.extent.height == window_extent.height);
}

void FrameResources::evict_cached_target(const Target &target) {
    stats.target_bytes -= target.bytes();
    stats.cached_target_bytes -= target.bytes();
    --stats.cached_entries;
    ++stats.evictions;
}

void FrameResources::clear_targets() {
    for (const auto &target : targets)
        evict_cached_target(target);
    targets.clear();
}

void FrameResources::set_window_extent(VkExtent2D extent) {
    if (window_extent.width == extent.width && window_extent.height == extent.height)
        return;
    window_extent = extent;
    targets.retain([&](const Target &target) {
        if (can_cache_target(target))
            return true;
        evict_cached_target(target);
        return false;
    });
}

void FrameResources::begin_frame() {
    ++frame_index;
    targets.retain([&](const Target &target) {
        if (target.use != TargetUse::Transient || can_cache_target(target))
            return true;
        evict_cached_target(target);
        return false;
    });
}

void FrameResources::clear_buffers() {
    for (const auto &buffer : buffers) {
        stats.buffer_bytes -= buffer.capacity;
        stats.cached_buffer_bytes -= buffer.capacity;
        --stats.cached_entries;
        ++stats.evictions;
    }
    buffers.clear();
}

void FrameResources::release(Target target, bool reusable) {
    if (!target.managed)
        return;
    reusable &= target.image.check().is_ok();
    if (reusable && can_cache_target(target) && can_cache(target.bytes())) {
        stats.cached_target_bytes += target.bytes();
        ++stats.cached_entries;
        targets.push(rstd::move(target));
    } else {
        stats.target_bytes -= target.bytes();
        ++stats.evictions;
    }
}

void FrameResources::release(FrameBuffer buffer, bool reusable) {
    if (!buffer.capacity)
        return;
    if (reusable && can_cache(buffer.capacity)) {
        stats.cached_buffer_bytes += buffer.capacity;
        ++stats.cached_entries;
        buffers.push(rstd::move(buffer));
    } else {
        stats.buffer_bytes -= buffer.capacity;
        ++stats.evictions;
    }
}

auto FrameResources::target(vk::TextureContext &textures, VkExtent2D extent, vrento::TextureFormat format,
                            TargetUse use, Index samples, vrento::texture::TextureMemoryPurpose purpose)
    -> Result<Target, Error> {
    namespace tex = vrento::texture;
    const auto aspect = tex::format_aspect(format);
    for (usize i {}; i < targets.len(); ++i) {
        if (targets[i].extent.width != extent.width || targets[i].extent.height != extent.height ||
            targets[i].use != use || targets[i].image.description().format != format ||
            targets[i].image.description().samples != samples)
            continue;
        if (targets[i].memory_purpose != purpose) {
            rstd_try(textures.SetMemoryPurpose(targets[i].image, purpose),
                     Err(Error::texture(Stage::Allocation, rstd::move(_e))));
            targets[i].memory_purpose = purpose;
        }
        auto result = take(targets, i);
        result.origin = {};
        result.surface_coordinates = false;
        if (result.use == TargetUse::Transient)
            result.last_used_frame = frame_index;
        stats.cached_target_bytes -= result.bytes();
        --stats.cached_entries;
        ++stats.target_hits;
        return Ok(rstd::move(result));
    }
    auto bytes = target_bytes(extent, format, samples);
    if (!fits(bytes, stats.target_bytes, limits.max_target_bytes))
        clear_targets();
    if (!fits(bytes, stats.target_bytes, limits.max_target_bytes))
        return Err(budget_failure("frame_target_bytes"_str, stats.target_bytes + bytes, limits.max_target_bytes));
    Target result;
    result.extent = extent;
    result.use = use;
    if (use == TargetUse::Transient)
        result.last_used_frame = frame_index;
    result.memory_purpose = purpose;
    vrento::texture::TextureDesc image;
    image.extent = { extent.width, extent.height, 1 };
    image.format = format;
    image.samples = samples;
    image.memory_purpose = purpose;
    image.usage = tex::is_depth_stencil(aspect) ? tex::Usage::DepthAttachment : tex::Usage::ColorAttachment;
    if (aspect == tex::Aspect::Color && samples == 1)
        image.usage = image.usage | tex::Usage::Sampled | tex::Usage::TransferSource;
    tex::ViewDesc view;
    view.range.aspect = aspect;
    result.image = rstd_try(textures.CreateTexture(image), Err(allocation_failure(VkResult(_e.native))));
    result.view = rstd_try(textures.CreateView(result.image, view), Err(allocation_failure(VkResult(_e.native))));
    result.binding = Some(rstd::sync::Arc<dyn<vk::GraphBinding>>::make_in(memory_allocator(MemoryKind::RenderCache),
                                                                          vk::GraphTextureBinding(result.view)));
    ++stats.target_allocations;
    stats.target_bytes += bytes;
    if (stats.target_bytes > stats.peak_target_bytes)
        stats.peak_target_bytes = stats.target_bytes;
    return Ok(rstd::move(result));
}

auto FrameResources::buffer(const vk::Device &device, Serial bytes, FrameBufferKind kind)
    -> Result<FrameBuffer, Error> {
    if (kind == FrameBufferKind::Storage && bytes > device.limits().maxStorageBufferRange)
        return Err(Error::limit_exceeded("storage_buffer_bytes"_str, bytes, device.limits().maxStorageBufferRange));
    auto best = buffers.len();
    for (usize i {}; i < buffers.len(); ++i)
        if (buffers[i].kind == kind && buffers[i].capacity >= bytes &&
            (best == buffers.len() || buffers[i].capacity < buffers[best].capacity))
            best = i;
    if (best != buffers.len()) {
        auto result = take(buffers, best);
        stats.cached_buffer_bytes -= result.capacity;
        --stats.cached_entries;
        ++stats.buffer_hits;
        return Ok(rstd::move(result));
    }
    Serial capacity = 256;
    while (capacity < bytes && capacity <= (~Serial {} / 2))
        capacity *= 2;
    if (capacity < bytes || (kind == FrameBufferKind::Storage && capacity > device.limits().maxStorageBufferRange))
        capacity = bytes;
    if (!fits(capacity, stats.buffer_bytes, limits.max_buffer_bytes))
        clear_buffers();
    if (!fits(capacity, stats.buffer_bytes, limits.max_buffer_bytes))
        return Err(budget_failure("frame_buffer_bytes"_str, stats.buffer_bytes + capacity, limits.max_buffer_bytes));
    VkBufferCreateInfo info { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    info.size = capacity;
    info.usage = kind == FrameBufferKind::Storage   ? VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
                 : kind == FrameBufferKind::Uniform ? VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT
                                                    : VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    auto request = kind == FrameBufferKind::Readback ? vvk::MemoryRequest::Readback() : vvk::MemoryRequest::Upload();
    auto allocation = rstd_try(device.create_buffer(info, request), Err(allocation_failure(_e.api_result)));
    FrameBuffer result { rstd::move(allocation), capacity, kind };
    ++stats.buffer_allocations;
    stats.buffer_bytes += capacity;
    if (stats.buffer_bytes > stats.peak_buffer_bytes)
        stats.peak_buffer_bytes = stats.buffer_bytes;
    return Ok(rstd::move(result));
}
} // namespace vui::gpu::detail
