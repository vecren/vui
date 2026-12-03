module vui.host;
import :diagnostics;
import vui;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::host::detail {
namespace {
using rstd::cmp::max;
using rstd::cmp::min;

constexpr Scalar margin = 9, padding = 8, row_height = 15, label_width = 103;
constexpr Scalar panel_width = 208, min_width = 178, chart_height = 19, chart_gap = 4;
constexpr Scalar chart_limit_ms = 1000.0 / 30;
constexpr usize chart_samples{32};

auto time_value(Option<Scalar> time) -> String {
    return time && finite(*time) && *time >= 0 ? rstd::format("{:.1f}", *time) : String::make("--"_str);
}

auto integer_value(Option<Serial> value) -> String {
    return value ? rstd::format("{}", *value) : String::make("--"_str);
}

void shape(Vec<FrameDraw> &draws, Shape value, Color color) {
    draws.push(FrameDraw::Shape(value, color, Scalar{}, Transform{}, no_clip, RenderId{}));
}

void draw_chart(Vec<FrameDraw> &draws, Rect rect, slice<Scalar> intervals) {
    shape(draws, Shape::rounded_rect(rect, 2), Color::from_srgba8(255, 255, 255, 18).unwrap());
    const auto length = min(chart_samples, intervals.len());
    const auto step = (rect.width - 4) / Scalar(chart_samples.to_primitive());
    const auto regular = Color::from_srgba8(116, 211, 207).unwrap();
    const auto spike = Color::from_srgba8(255, 187, 104).unwrap();
    for (usize i{}; i < length; ++i) {
        const auto ms = intervals[intervals.len() - length + i];
        if (!finite(ms) || ms <= 0)
            continue;
        const auto height = max(1.0, min(ms / chart_limit_ms, 1.0) * (rect.height - 4));
        const auto x = rect.x + 2 + Scalar((chart_samples - length + i).to_primitive()) * step;
        shape(draws, Shape::rectangle({x, rect.y + rect.height - 2 - height, step - 1, height}),
              ms > chart_limit_ms ? spike : regular);
    }
}
} // namespace

void DiagnosticsOverlay::draw_text(Vec<FrameDraw> &draws, Option<TextLayout> &cache, ref<str> value, Rect bounds,
                                   Color color, TextAlignment alignment) {
    if (!cache || cache->text() != value || cache->logical_bounds().width != bounds.width) {
        TextRequest request;
        request.text = value;
        request.family = "monospace"_str;
        request.size = 11;
        request.width = Some(bounds.width);
        request.line_height = Some(bounds.height);
        request.alignment = alignment;
        request.wrap = TextWrap::None;
        request.max_lines = 1;
        request.overflow = TextOverflow::Ellipsis;
        auto layout = (*text_)->layout(rstd::move(request));
        cache = layout.is_ok() ? Some(rstd::move(layout).unwrap()) : None<TextLayout>();
    }
    if (cache)
        draws.push(
            FrameDraw::Text(TextLayout(*cache), Point{bounds.x, bounds.y}, color, Transform{}, no_clip, RenderId{}));
}

auto DiagnosticsOverlay::draw(const SurfaceInfo &surface, Insets insets, const DiagnosticSample &sample)
    -> Vec<FrameDraw> {
    Vec<FrameDraw> draws;
    constexpr auto height = 2 * padding + row_count_ * row_height + chart_gap + chart_height;
    const auto available_width = surface.logical_size.width - insets.left - insets.right - 2 * margin;
    const auto available_height = surface.logical_size.height - insets.top - insets.bottom - 2 * margin;
    if (available_width < min_width || available_height < height)
        return draws;
    if (!text_)
        text_ = Some(Box<vectext::SystemTextService>::make());

    const Rect panel{insets.left + margin, surface.logical_size.height - insets.bottom - margin - height,
                     min(available_width, panel_width), height};
    shape(draws, Shape::rounded_rect(panel, 7), Color::from_srgba8(21, 24, 29, 221).unwrap());
    const auto label_color = Color::from_srgba8(181, 191, 202).unwrap();
    const auto value_color = Color::from_srgba8(242, 246, 250).unwrap();
    const auto &history = sample.frame_intervals_ms;
    const auto frame = history.is_empty() ? None<Scalar>() : Some(Scalar(history[history.len() - usize(1)]));
    const ref<str> labels[row_count_]{"Frame"_str, "UI / GPU"_str, "UI / Render rev"_str, "Items / Batches"_str,
                                      sample.allocator_memory ? "GPU alloc"_str : "GPU mem"_str};
    const String values[row_count_]{
        frame ? rstd::format("{} ms", time_value(frame).as_str()) : time_value(frame),
        rstd::format("{} / {} ms", time_value(sample.ui_ms).as_str(), time_value(sample.gpu_ms).as_str()),
        rstd::format("{} / {}", integer_value(sample.ui_revision).as_str(),
                     integer_value(sample.render_revision).as_str()),
        rstd::format("{} / {}", integer_value(sample.items).as_str(), integer_value(sample.batches).as_str()),
        sample.gpu_bytes ? rstd::format("{:.1f} MiB", Scalar(*sample.gpu_bytes) / (1024 * 1024))
                         : String::make("--"_str),
    };
    const auto x = panel.x + padding;
    const auto width = panel.width - 2 * padding;
    auto y = panel.y + padding;
    for (unsigned i = 0; i < row_count_; ++i) {
        draw_text(draws, rows_[i].label, labels[i], {x, y, label_width, row_height}, label_color, TextAlignment::Left);
        draw_text(draws, rows_[i].value, values[i].as_str(), {x + label_width, y, width - label_width, row_height},
                  value_color, TextAlignment::Right);
        y += row_height;
        if (i == 0) {
            draw_chart(draws, {x, y + chart_gap / 2, width, chart_height}, history);
            y += chart_height + chart_gap;
        }
    }
    return draws;
}
} // namespace vui::host::detail
