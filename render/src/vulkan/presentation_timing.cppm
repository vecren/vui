module vui.render:vulkan.presentation_timing;
import vrento;
import :vulkan.renderer;
import :common.memory;

using namespace rstd::prelude;

namespace vui::gpu::detail {
struct PresentationRequest {
    Serial id {};
    VkPresentTimingInfoEXT timing { VK_STRUCTURE_TYPE_PRESENT_TIMING_INFO_EXT };
    VkPresentTimingsInfoEXT timings { VK_STRUCTURE_TYPE_PRESENT_TIMINGS_INFO_EXT };
    VkPresentId2KHR identifier { VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR };
    VkPresentTimeGOOGLE google_time {};
    VkPresentTimesInfoGOOGLE google_times { VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE };
};

class PresentationTiming {
    struct Pending {
        Serial id;
        FrameIdentity frame;
    };
    struct ClockDomain {
        VkTimeDomainKHR type;
        Serial id;
    };
    static constexpr Index capacity = 32;
    MemoryVector<Pending> pending_ = cache_vector<Pending>();
    Serial next_id_ {};
    Option<ClockDomain> clock_;
    Serial clock_counter_ {};
    VkPresentStageFlagsEXT stage_ {};
    bool absolute_time_ {};
    bool accepting_ {};
    PFN_vkGetSwapchainTimeDomainPropertiesEXT domains_ {};
    PFN_vkGetPastPresentationTimingEXT get_ext_ {};
    PFN_vkGetPastPresentationTimingGOOGLE get_google_ {};

    void resolve_clock(const vrento::vulkan::Device &);
    void complete(Vec<PresentationSample> &, Serial id, Serial time, VkTimeDomainKHR);

  public:
    void reset();
    void configure(const vrento::vulkan::Device &, bool enabled);
    auto available() const -> bool { return accepting_ && ((get_ext_ && clock_.is_some()) || get_google_); }
    auto monotonic() const -> bool {
        return available() && (get_google_ || clock_->type == VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR);
    }
    void stop_requests() { accepting_ = false; }
    void prepare(VkPresentInfoKHR &, PresentationRequest &, Option<Serial> target_ns);
    void queued(Serial id, FrameIdentity frame);
    auto poll(const vrento::vulkan::Device &) -> Vec<PresentationSample>;
};
} // namespace vui::gpu::detail
