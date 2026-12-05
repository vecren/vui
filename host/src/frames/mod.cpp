module;
#if __is_target_environment(android)
#include <android/log.h>
#endif

module vui.host;
import :frames;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::host::detail {
namespace {
auto limit_stage_name(gpu::Stage stage) -> ref<str> {
    switch (stage) {
    case gpu::Stage::DrawLimit: return "DrawLimit"_str;
    case gpu::Stage::TextCacheLimit: return "TextCacheLimit"_str;
    case gpu::Stage::ImageCacheLimit: return "ImageCacheLimit"_str;
    case gpu::Stage::FrameResourceLimit: return "FrameResourceLimit"_str;
    default: return "unknown"_str;
    }
}

void warn_frame_limit(gpu::Stage stage, ref<str> details, Serial repeated) {
    auto name = limit_stage_name(stage);
#if __is_target_environment(android)
    auto message = rstd::format("frame skipped stage={} {} repeated={}", name, details, repeated);
    const auto bytes = message.as_str()->as_bytes();
    __android_log_print(ANDROID_LOG_WARN, "Vui", "%.*s", int(bytes.len().to_primitive()),
                        reinterpret_cast<const char *>(bytes.as_raw_ptr()));
#else
    rstd::io::eprintln("Vui warning frame skipped stage={} {} repeated={}", name, details, repeated);
#endif
}
} // namespace

FrameLimitWarnings::~FrameLimitWarnings() {
    for (const auto &warning : warnings_)
        if (warning.repeated)
            warn_frame_limit(warning.stage, warning.name.as_str(), warning.repeated);
}

void FrameLimitWarnings::record(const gpu::Error &error, Serial now) {
    constexpr Serial interval_ns = 5'000'000'000;
    auto name = error.limit_name ? error.limit_name->as_str() : "unnamed_limit"_str;
    auto details = error.limit_message().unwrap_or(name);
    for (auto &warning : warnings_) {
        if (warning.stage != error.stage || warning.name.as_str() != name)
            continue;
        if (warning.repeated != ~Serial {})
            ++warning.repeated;
        if (now >= warning.reported_ns && now - warning.reported_ns >= interval_ns) {
            warn_frame_limit(error.stage, details, warning.repeated);
            warning.reported_ns = now;
            warning.repeated = 0;
        }
        return;
    }
    warnings_.push({ error.stage, String::make(name), now });
    warn_frame_limit(error.stage, details, 0);
}
} // namespace vui::host::detail

namespace vui::host {
void configure_damage_from_env(gpu::DrawOptions &draw) {
    const auto flag = rstd::env::var("VUI_DAMAGE"_str);
    if (!flag)
        return;
    const auto value = flag->as_str();
    const bool hint = value == "present"_str;
    if (!hint && value != "1"_str)
        return;
    draw.measure_damage = true;
    draw.present_damage_hint = hint;
}
} // namespace vui::host
