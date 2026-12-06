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
using vrento::vulkan::GpuMemoryBreakdown;
using vrento::vulkan::GpuMemorySource;
using vrento::vulkan::GpuMemoryUsage;

constexpr Scalar margin = 10, padding = 9, panel_width = 286, min_width = 270;
constexpr Scalar header_height = 28, header_small_height = 16, fps_unit_width = 24, frame_time_width = 90;
constexpr Scalar chart_height = 17, chart_gap = 3, rows_gap = 4;
constexpr Scalar row_height = 13, label_width = 100, column_gap = 6, row_font = 10.5;
constexpr Scalar memory_bar_height = 4, memory_gap = 3, legend_gap = 10;
constexpr Scalar legend_swatch = 5, legend_inset = 9, legend_font = 10;
constexpr auto memory_unit = ByteUnit::MB;
constexpr Scalar chart_limit_ms = 1000.0 / 30;

struct MemoryCategory {
    ref<str> label;
    VkDeviceSize GpuMemoryBreakdown::*bytes;
    Index red, green, blue;
};
constexpr MemoryCategory memory_categories[] {
    { "Images"_str, &GpuMemoryBreakdown::images_bytes, 0x72, 0xb7, 0xf0 },
    { "Glyphs"_str, &GpuMemoryBreakdown::glyph_atlas_bytes, 0xad, 0x98, 0xf0 },
    { "Targets"_str, &GpuMemoryBreakdown::render_targets_bytes, 0x70, 0xcf, 0xb3 },
    { "Buffers"_str, &GpuMemoryBreakdown::buffers_bytes, 0xe9, 0xad, 0x72 },
    { "Other"_str, &GpuMemoryBreakdown::unclassified_bytes, 0xb4, 0xbf, 0xcb },
    { "Pool free"_str, &GpuMemoryBreakdown::pool_free_bytes, 0x62, 0x6e, 0x81 },
};
struct RamCategory {
    MemoryKind kind;
    ref<str> label;
    Index red, green, blue;
};
constexpr RamCategory ram_categories[] {
    { MemoryKind::ImageEncoded, "Encoded"_str, 0x72, 0xb7, 0xf0 },
    { MemoryKind::ImageDecode, "Decode"_str, 0xad, 0x98, 0xf0 },
    { MemoryKind::ImagePixels, "Pixels"_str, 0x70, 0xcf, 0xb3 },
    { MemoryKind::ImageUpload, "Upload"_str, 0xe9, 0xad, 0x72 },
    { MemoryKind::ImageControl, "Image cache"_str, 0xb4, 0xbf, 0xcb },
    { MemoryKind::FramePlan, "Frame plan"_str, 0xe0, 0x87, 0xb5 },
    { MemoryKind::FramePlanner, "Planner"_str, 0xd7, 0xcb, 0x7b },
};

auto time_value(Option<Scalar> time) -> String {
    return time && finite(*time) && *time >= 0 ? rstd::format("{:.1f}", *time) : String::make("--"_str);
}

auto integer_value(Option<Serial> value) -> String {
    return value ? rstd::format("{}", *value) : String::make("--"_str);
}

auto cache_value(Serial bytes, Option<Serial> budget, Option<Serial> evictions = {}) -> String {
    const auto used = bytes_in(bytes, memory_unit);
    const auto symbol = byte_unit_symbol(memory_unit);
    auto memory = budget ? rstd::format("{:.2f} / {:.2f} {}", used, bytes_in(*budget, memory_unit), symbol)
                         : rstd::format("{:.2f} {}", used, symbol);
    return evictions ? rstd::format("{} · {} ev", memory.as_str(), *evictions) : rstd::move(memory);
}

auto memory_overview(const Option<GpuMemoryUsage> &usage) -> String {
    if (!usage)
        return "--"_Str;
    const auto used = bytes_in(usage->usage_bytes, memory_unit);
    return rstd::format("{:.1f} {}", used, byte_unit_symbol(memory_unit));
}

auto memory_legend_value(Serial bytes) -> String {
    const auto value = bytes_in(bytes, memory_unit);
    const auto symbol = byte_unit_symbol(memory_unit);
    if (value < 0.01)
        return rstd::format("<0.01 {}", symbol);
    if (value < 1000)
        return rstd::format("{:.2f} {}", value, symbol);
    if (value < 10000)
        return rstd::format("{:.1f} {}", value, symbol);
    return rstd::format("{:.0f} {}", value, symbol);
}

void shape(Vec<FrameDraw> &draws, Shape value, Color color) {
    draws.push(FrameDraw::Shape(value, color, Scalar {}, Transform {}, no_clip, RenderId {}));
}

void draw_chart(Vec<FrameDraw> &draws, Rect rect, slice<Scalar> intervals) {
    const auto baseline = rect.y + rect.height - 1;
    shape(draws, Shape::rectangle({ rect.x, baseline, rect.width, 1 }), Color::from_srgba8(157, 197, 231, 76).unwrap());
    const auto length = min(diagnostic_history_capacity, intervals.len());
    const auto step = rect.width / Scalar(diagnostic_history_capacity.to_primitive());
    const auto regular = Color::from_srgba8(145, 198, 242).unwrap();
    const auto spike = Color::from_srgba8(196, 226, 250).unwrap();
    for (usize i {}; i < length; ++i) {
        const auto ms = intervals[intervals.len() - length + i];
        if (!finite(ms) || ms <= 0)
            continue;
        const auto height = max(1.0, min(ms / chart_limit_ms, 1.0) * (rect.height - 1));
        const auto x = rect.x + Scalar((diagnostic_history_capacity - length + i).to_primitive()) * step;
        shape(draws, Shape::rectangle({ x, baseline - height, step - 1, height }), ms > chart_limit_ms ? spike : regular);
    }
}
} // namespace

void DiagnosticsOverlay::draw_text(Vec<FrameDraw> &draws, Option<TextLayout> &cache, ref<str> value, Rect bounds,
                                   Color color, TextAlignment alignment, Scalar size, bool bold) {
    if (!cache || cache->text() != value || cache->logical_bounds().width != bounds.width) {
        TextRequest request;
        request.text = value;
        request.family = "monospace"_str;
        request.size = size;
        request.bold = bold;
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
            FrameDraw::Text(TextLayout(*cache), Point { bounds.x, bounds.y }, color, Transform {}, no_clip, RenderId {}));
}

void DiagnosticsOverlay::draw_memory_breakdown(Vec<FrameDraw> &draws, Rect rect, slice<MemoryEntry> entries,
                                              Serial total, unsigned columns, Row *rows) {
    const auto label_color = Color::from_srgba8(181, 191, 202).unwrap();
    const auto value_color = Color::from_srgba8(242, 246, 250).unwrap();
    const auto bar_y = rect.y + memory_gap;
    const auto legend_y = bar_y + memory_bar_height + memory_gap;

    const auto cell_width = (rect.width - (columns - 1) * legend_gap) / columns;
    const auto cell_value_width = columns == 1 ? cell_width - label_width - column_gap : 62.0;
    auto left = rect.x;
    Serial cumulative {};
    unsigned cell {};
    for (usize index {}; index < entries.len(); ++index) {
        const auto &category = entries[index];
        const auto bytes = category.bytes;
        if (!bytes)
            continue;
        cumulative += bytes;
        const auto right = rect.x + rect.width * (Scalar(cumulative) / Scalar(total));
        if (right > left)
            shape(draws, Shape::rectangle({ left, bar_y, right - left, memory_bar_height }), category.color);
        left = right;

        const auto x = rect.x + (cell % columns) * (cell_width + legend_gap);
        const auto y = legend_y + (cell / columns) * row_height;
        const auto value_x = x + cell_width - cell_value_width;
        shape(draws, Shape::rectangle({ x, y + (row_height - legend_swatch) / 2, legend_swatch, legend_swatch }), category.color);
        const auto value = memory_legend_value(bytes);
        auto &layout = rows[index.to_primitive()];
        draw_text(draws, layout.label, category.label, { x + legend_inset, y, value_x - x - legend_inset - memory_gap, row_height },
                  label_color, TextAlignment::Left, legend_font);
        draw_text(draws, layout.value, value.as_str(), { value_x, y, cell_value_width, row_height },
                  value_color, TextAlignment::Right, legend_font);
        ++cell;
    }
}

auto DiagnosticsOverlay::draw(const SurfaceInfo &surface, Insets insets, const DiagnosticSample &sample)
    -> Vec<FrameDraw> {
    Vec<FrameDraw> draws;
    const auto &images = sample.image_cache;
    const unsigned row_count = images.retention_limit_bytes ? max_rows_ : max_rows_ - 1;
    const auto base_height = 2 * padding + header_height + chart_gap + chart_height + rows_gap + row_count * row_height;
    const auto available_width = surface.logical_size.width - insets.left - insets.right - 2 * margin;
    const auto available_height = surface.logical_size.height - insets.top - insets.bottom - 2 * margin;
    if (available_width < min_width || available_height < base_height)
        return draws;
    static_assert(sizeof(memory_categories) / sizeof(MemoryCategory) == memory_categories_);
    static_assert(sizeof(ram_categories) / sizeof(RamCategory) == ram_categories_);
    const auto *gpu_breakdown = sample.gpu_memory && sample.gpu_memory->breakdown ? &*sample.gpu_memory->breakdown : nullptr;
    unsigned gpu_categories {}, live_categories {};
    Serial live_bytes {}, idle_bytes {};
    if (gpu_breakdown && gpu_breakdown->block_bytes)
        for (const auto &category : memory_categories)
            gpu_categories += gpu_breakdown->*category.bytes != 0;
    for (const auto &category : ram_categories) {
        const auto &area = sample.memory.areas[unsigned(category.kind)];
        live_bytes += area.live_bytes;
        idle_bytes += area.idle_bytes;
        live_categories += area.live_bytes != 0;
    }
    const auto legend_columns = available_width >= panel_width ? 2u : 1u;
    auto breakdown_height = [legend_columns](unsigned categories) {
        const auto rows = (categories + legend_columns - 1) / legend_columns;
        return 3 * memory_gap + memory_bar_height + rows * row_height;
    };
    auto height = base_height;
    const bool show_ram_totals = sample.memory.mapped_bytes && available_height >= height + 2 * row_height;
    if (show_ram_totals)
        height += 2 * row_height;
    const auto ram_height = breakdown_height(live_categories);
    const bool show_ram_breakdown = live_categories && available_height >= height + ram_height;
    if (show_ram_breakdown)
        height += ram_height;
    const auto gpu_height = breakdown_height(gpu_categories);
    const bool show_gpu_breakdown = gpu_categories && available_height >= height + gpu_height;
    if (show_gpu_breakdown)
        height += gpu_height;
    if (!text_)
        text_ = Some(Box<vectext::SystemTextService>::make());

    const Rect panel { insets.left + margin, surface.logical_size.height - insets.bottom - margin - height, min(available_width, panel_width), height };
    shape(draws, Shape::rounded_rect(panel, 6), Color::from_srgba8(23, 26, 34, 250).unwrap());
    const auto label_color = Color::from_srgba8(181, 191, 202).unwrap();
    const auto value_color = Color::from_srgba8(242, 246, 250).unwrap();
    const auto time_color = Color::from_srgba8(160, 215, 249).unwrap();
    const auto cache_color = Color::from_srgba8(216, 197, 244).unwrap();
    const auto &history = sample.frame_intervals_ms;
    Scalar elapsed {};
    usize frames {};
    Option<Scalar> frame;
    for (const auto ms : history) {
        if (!finite(ms) || ms <= 0)
            continue;
        elapsed += ms;
        ++frames;
        frame = Some(Scalar(ms));
    }
    const auto fps = elapsed > 0 ? rstd::format("{:.0f}", 1000 * Scalar(frames.to_primitive()) / elapsed) : "--"_Str;
    const auto interval = rstd::format("{} ms", time_value(frame).as_str());
    const auto x = panel.x + padding;
    const auto width = panel.width - 2 * padding;
    auto y = panel.y + padding;
    const auto fps_width = width - frame_time_width - fps_unit_width - 2 * column_gap;
    draw_text(draws, fps_, fps.as_str(), { x, y, fps_width, header_height }, value_color, TextAlignment::Left, 24, true);
    const auto number_width = fps_ && !fps_->lines().is_empty() ? fps_->lines()[usize()].logical.width : 0;
    const auto small_y = y + header_height - header_small_height;
    draw_text(draws, fps_unit_, "fps"_str, { x + number_width + column_gap, small_y, fps_unit_width, header_small_height }, label_color, TextAlignment::Left, 11);
    draw_text(draws, frame_time_, interval.as_str(), { x + width - frame_time_width, small_y, frame_time_width, header_small_height }, time_color, TextAlignment::Right, 13);
    y += header_height + chart_gap;
    draw_chart(draws, { x, y, width, chart_height }, history);
    y += chart_height + rows_gap;

    constexpr unsigned memory_row = 3, ram_row = 4;
    const ref<str> labels[max_rows_] {
        "UI / GPU"_str,
        "Items / Batches"_str,
        "UI / Render rev"_str,
        sample.gpu_memory && sample.gpu_memory->source == GpuMemorySource::Allocator ? "VRAM alloc"_str : "VRAM"_str,
        "Vui RAM live"_str,
        "Images VRAM"_str,
        "Image retention"_str,
    };
    const String values[max_rows_] {
        rstd::format("{} / {} ms", time_value(sample.ui_ms).as_str(), time_value(sample.gpu_ms).as_str()),
        rstd::format("{} / {}", integer_value(sample.items).as_str(), integer_value(sample.batches).as_str()),
        rstd::format("{} / {}", integer_value(sample.ui_revision).as_str(), integer_value(sample.render_revision).as_str()),
        memory_overview(sample.gpu_memory),
        cache_value(live_bytes, {}),
        cache_value(images.gpu_bytes, {}),
        cache_value(images.retained_bytes, Some(Serial(images.retention_limit_bytes)), Some(Serial(images.evictions))),
    };
    const auto value_x = x + label_width + column_gap;
    const auto value_width = width - label_width - column_gap;
    for (unsigned i = 0; i < row_count; ++i) {
        draw_text(draws, rows_[i].label, labels[i], { x, y, label_width, row_height }, label_color, TextAlignment::Left, row_font);
        draw_text(draws, rows_[i].value, values[i].as_str(), { value_x, y, value_width, row_height }, i > memory_row ? cache_color : value_color, TextAlignment::Right, row_font);
        y += row_height;
        if (i == memory_row && show_gpu_breakdown) {
            MemoryEntry entries[memory_categories_] {};
            for (unsigned index {}; index < memory_categories_; ++index) {
                const auto &category = memory_categories[index];
                entries[index] = { category.label, gpu_breakdown->*category.bytes,
                                   Color::from_srgba8(category.red, category.green, category.blue).unwrap() };
            }
            draw_memory_breakdown(draws, { x, y, width, gpu_height }, slice<MemoryEntry>::from_raw_parts(entries, usize(memory_categories_)),
                                  gpu_breakdown->block_bytes, legend_columns, memory_rows_);
            y += gpu_height;
        }
        if (i == ram_row && show_ram_totals) {
            auto row = [&](Row &layout, ref<str> label, Serial bytes) {
                const auto formatted = cache_value(bytes, {});
                draw_text(draws, layout.label, label, { x, y, label_width, row_height }, label_color, TextAlignment::Left, row_font);
                draw_text(draws, layout.value, formatted.as_str(), { value_x, y, value_width, row_height }, cache_color, TextAlignment::Right, row_font);
                y += row_height;
            };
            row(ram_mapped_, "RAM mapped"_str, sample.memory.mapped_bytes);
            row(ram_idle_, "RAM pools idle"_str, idle_bytes);
        }
        if (i == ram_row && show_ram_breakdown) {
            MemoryEntry entries[ram_categories_] {};
            for (unsigned index {}; index < ram_categories_; ++index) {
                const auto &category = ram_categories[index];
                entries[index] = { category.label, sample.memory.areas[unsigned(category.kind)].live_bytes,
                                   Color::from_srgba8(category.red, category.green, category.blue).unwrap() };
            }
            draw_memory_breakdown(draws, { x, y, width, ram_height }, slice<MemoryEntry>::from_raw_parts(entries, usize(ram_categories_)),
                                  live_bytes, legend_columns, ram_rows_);
            y += ram_height;
        }
    }
    return draws;
}
} // namespace vui::host::detail
