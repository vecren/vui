module vui.host;
import :frames;

using namespace rstd::literals;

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
