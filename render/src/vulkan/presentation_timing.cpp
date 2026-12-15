module vui.render;
import vrento;
import :vulkan.presentation_timing;

using namespace rstd::prelude;
using vrento::vulkan::Device;

namespace vui::gpu::detail {
void PresentationTiming::reset() {
    pending_.clear();
    next_id_ = 0;
    clock_ = None();
    clock_counter_ = 0;
    stage_ = 0;
    absolute_time_ = false;
    accepting_ = false;
    domains_ = nullptr;
    get_ext_ = nullptr;
    get_google_ = nullptr;
}

void PresentationTiming::resolve_clock(const Device &device) {
    constexpr Index max_domains = 16;
    VkTimeDomainKHR clocks[max_domains];
    Serial ids[max_domains];
    VkSwapchainTimeDomainPropertiesEXT domains { VK_STRUCTURE_TYPE_SWAPCHAIN_TIME_DOMAIN_PROPERTIES_EXT };
    domains.timeDomainCount = max_domains;
    domains.pTimeDomains = clocks;
    domains.pTimeDomainIds = ids;
    clock_ = None();
    const auto result = domains_(*device.handle(), *device.swapchain().handle(), &domains, &clock_counter_);
    if (result != VK_SUCCESS && result != VK_INCOMPLETE)
        return;
    for (Index i = 0; i < domains.timeDomainCount; ++i) {
        if (!clock_ || clocks[i] == VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR)
            clock_ = Some(ClockDomain { clocks[i], ids[i] });
        if (clocks[i] == VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR)
            break;
    }
}

void PresentationTiming::configure(const Device &device, bool enabled) {
    reset();
    if (!enabled)
        return;
    const auto &handle = device.handle();
    auto resolve = [&](const char *name) {
        return handle.Dispatch().vkGetDeviceProcAddr(*handle, name);
    };
    const auto timing = device.swapchain().present_timing();
    if (timing.stages) {
        const auto set_size = reinterpret_cast<PFN_vkSetSwapchainPresentTimingQueueSizeEXT>(
            resolve("vkSetSwapchainPresentTimingQueueSizeEXT"));
        const auto get_times = reinterpret_cast<PFN_vkGetPastPresentationTimingEXT>(
            resolve("vkGetPastPresentationTimingEXT"));
        domains_ = reinterpret_cast<PFN_vkGetSwapchainTimeDomainPropertiesEXT>(
            resolve("vkGetSwapchainTimeDomainPropertiesEXT"));
        if (get_times && set_size && domains_) {
            resolve_clock(device);
            if (clock_ && set_size(*handle, *device.swapchain().handle(), capacity) == VK_SUCCESS) {
                stage_ = timing.stages;
                absolute_time_ = timing.absolute_time;
                get_ext_ = get_times;
                accepting_ = true;
                return;
            }
        }
    }
    if (device.capabilities().google_display_timing)
        get_google_ = reinterpret_cast<PFN_vkGetPastPresentationTimingGOOGLE>(
            resolve("vkGetPastPresentationTimingGOOGLE"));
    accepting_ = get_google_ != nullptr;
}

void PresentationTiming::prepare(VkPresentInfoKHR &present, PresentationRequest &request, Option<Serial> target_ns) {
    if (!available() || pending_.len() == usize(capacity) || next_id_ == ~Serial {})
        return;
    request.id = ++next_id_;
    if (get_ext_) {
        request.timing.presentStageQueries = stage_;
        request.timing.timeDomainId = clock_->id;
        request.timing.targetTimeDomainPresentStage = stage_;
        if (absolute_time_ && target_ns && clock_->type == VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR) {
            request.timing.targetTime = *target_ns;
            request.timing.flags = VK_PRESENT_TIMING_INFO_PRESENT_AT_NEAREST_REFRESH_CYCLE_BIT_EXT;
        }
        request.timings.swapchainCount = 1;
        request.timings.pTimingInfos = &request.timing;
        request.timings.pNext = present.pNext;
        request.identifier.swapchainCount = 1;
        request.identifier.pPresentIds = &request.id;
        request.identifier.pNext = &request.timings;
        present.pNext = &request.identifier;
    } else {
        request.google_time.presentID = Index(request.id);
        request.google_time.desiredPresentTime = target_ns.unwrap_or(0);
        request.google_times.swapchainCount = 1;
        request.google_times.pTimes = &request.google_time;
        request.google_times.pNext = present.pNext;
        present.pNext = &request.google_times;
    }
}

void PresentationTiming::queued(Serial id, FrameIdentity frame) {
    if (id)
        pending_.push({ id, frame });
}

void PresentationTiming::complete(Vec<PresentationSample> &samples, Serial id, Serial time, VkTimeDomainKHR domain) {
    for (usize index {}; index < pending_.len(); ++index) {
        const auto &entry = pending_[index];
        if ((get_google_ ? Serial(Index(entry.id)) : entry.id) == id) {
            const bool monotonic = time && domain == VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR;
            samples.push({ entry.frame, time != 0, monotonic ? Some(time) : None<Serial>() });
            (void)pending_.remove(index);
            break;
        }
    }
}

auto PresentationTiming::poll(const Device &device) -> Vec<PresentationSample> {
    Vec<PresentationSample> samples;
    if (pending_.is_empty())
        return samples;
    const auto handle = *device.handle();
    const auto chain = *device.swapchain().handle();
    VkResult result {};
    if (get_ext_) {
        VkPastPresentationTimingInfoEXT query { VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_INFO_EXT };
        query.flags = VK_PAST_PRESENTATION_TIMING_ALLOW_OUT_OF_ORDER_RESULTS_BIT_EXT;
        query.swapchain = chain;
        VkPastPresentationTimingEXT timings[capacity] {};
        VkPresentStageTimeEXT times[capacity] {};
        for (Index i = 0; i < capacity; ++i) {
            timings[i].sType = VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_EXT;
            timings[i].presentStageCount = 1;
            timings[i].pPresentStages = &times[i];
        }
        VkPastPresentationTimingPropertiesEXT report { VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_PROPERTIES_EXT };
        report.presentationTimingCount = capacity;
        report.pPresentationTimings = timings;
        result = get_ext_(handle, &query, &report);
        if (result == VK_SUCCESS || result == VK_INCOMPLETE) {
            for (Index i = 0; i < report.presentationTimingCount; ++i) {
                const auto &timing = timings[i];
                if (!timing.reportComplete)
                    continue;
                const auto time = timing.presentStageCount && times[i].stage == stage_ ? Serial(times[i].time) : 0;
                complete(samples, timing.presentId, time, timing.timeDomain);
            }
            if (report.timeDomainsCounter != clock_counter_)
                resolve_clock(device);
        }
    } else if (get_google_) {
        VkPastPresentationTimingGOOGLE timings[capacity] {};
        Index count = capacity;
        result = get_google_(handle, chain, &count, timings);
        if (result == VK_SUCCESS || result == VK_INCOMPLETE) {
            for (Index i = 0; i < count; ++i)
                complete(samples, timings[i].presentID, timings[i].actualPresentTime, VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR);
            if (pending_.len() == usize(capacity)) {
                samples.push({ pending_[usize(0)].frame });
                (void)pending_.remove(usize(0));
            }
        }
    }
    if (result != VK_SUCCESS && result != VK_INCOMPLETE) {
        device.observe_result(result);
        for (const auto &entry : pending_)
            samples.push({ entry.frame });
        reset();
    }
    return samples;
}
} // namespace vui::gpu::detail
