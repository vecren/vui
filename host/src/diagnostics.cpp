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
    { "Main target"_str, &GpuMemoryBreakdown::main_render_targets_bytes, 0x4c, 0xc8, 0xd7 },
    { "Targets"_str, &GpuMemoryBreakdown::render_targets_bytes, 0x70, 0xcf, 0xb3 },
    { "Buffers"_str, &GpuMemoryBreakdown::buffers_bytes, 0xe9, 0xad, 0x72 },
    { "Other"_str, &GpuMemoryBreakdown::unclassified_bytes, 0xb4, 0xbf, 0xcb },
    { "Pool free"_str, &GpuMemoryBreakdown::pool_free_bytes, 0x62, 0x6e, 0x81 },
};
struct RamCategory {
    rstd::initializer_list<MemoryKind> kinds;
    ref<str> label;
    Index red, green, blue;
};
constexpr RamCategory ram_categories[] {
    { { MemoryKind::ImageEncoded }, "Encoded"_str, 0x72, 0xb7, 0xf0 },
    { { MemoryKind::ImageDecode }, "Decode"_str, 0xad, 0x98, 0xf0 },
    { { MemoryKind::ImagePixels, MemoryKind::ImageControl }, "Images"_str, 0x70, 0xcf, 0xb3 },
    { { MemoryKind::ImageUpload }, "Upload"_str, 0xe9, 0xad, 0x72 },
    { { MemoryKind::FramePlanner, MemoryKind::FramePlan }, "Planner"_str, 0xd7, 0xcb, 0x7b },
    { { MemoryKind::Document }, "Document"_str, 0x69, 0xc3, 0x94 },
    { { MemoryKind::Scene }, "Scene"_str, 0x52, 0xb4, 0xa8 },
    { { MemoryKind::DisplayList }, "Draw lists"_str, 0xed, 0x95, 0x83 },
    { { MemoryKind::Composition }, "Compose"_str, 0x88, 0xa1, 0xff },
    { { MemoryKind::RenderFrame, MemoryKind::RenderCache, MemoryKind::Host }, "Render"_str, 0xde, 0x77, 0xa0 },
    { { MemoryKind::Text }, "Text"_str, 0x9f, 0xb8, 0xf0 },
    { { MemoryKind::CpuRaster }, "CPU raster"_str, 0xd0, 0xb5, 0xa7 },
    { { MemoryKind::Localization }, "Locale"_str, 0xa9, 0xcd, 0x80 },
    { { MemoryKind::VulkanHost }, "Vulkan"_str, 0xff, 0xb4, 0x8c },
};

auto time_value(Option<Scalar> time) -> String {
    return time && finite(*time) && *time >= 0 ? rstd::format("{:.1f}", *time) : String::make("--"_str);
}

auto integer_value(Option<Serial> value) -> String {
    return value ? rstd::format("{}", *value) : String::make("--"_str);
}

auto ram_overview(Serial live, Serial mapped, Option<Serial> anonymous_total) -> String {
    const auto total = anonymous_total ? rstd::format("{:.2f}", bytes_in(*anonymous_total, memory_unit))
                                       : "--"_Str;
    return rstd::format("{:.2f} / {:.2f} / {} {}", bytes_in(live, memory_unit), bytes_in(mapped, memory_unit), total.as_str(), byte_unit_symbol(memory_unit));
}

auto rss_overview(const Option<rstd::process::ResidentMemory> &memory) -> String {
    if (!memory)
        return "--"_Str;
    return rstd::format("{:.2f} {}", bytes_in(memory->total_bytes.to_primitive(), memory_unit), byte_unit_symbol(memory_unit));
}

auto memory_overview(const Option<GpuMemoryUsage> &usage) -> String {
    if (!usage)
        return "--"_Str;
    const auto used = bytes_in(usage->usage_bytes, memory_unit);
    return rstd::format("{:.1f} {}", used, byte_unit_symbol(memory_unit));
}

auto memory_legend_value(Serial bytes, bool estimated) -> String {
    const auto value = bytes_in(bytes, memory_unit);
    const auto symbol = byte_unit_symbol(memory_unit);
    const auto prefix = estimated ? "~"_str : ""_str;
    if (value < 0.01)
        return rstd::format("{}<0.01 {}", prefix, symbol);
    if (value < 1000)
        return rstd::format("{}{:.2f} {}", prefix, value, symbol);
    if (value < 10000)
        return rstd::format("{}{:.1f} {}", prefix, value, symbol);
    return rstd::format("{}{:.0f} {}", prefix, value, symbol);
}

void shape(MemoryVector<FrameDraw> &draws, Shape value, Color color) {
    draws.push(FrameDraw::Shape(value, color, Scalar {}, Transform {}, no_clip, RenderId {}));
}

void draw_chart(MemoryVector<FrameDraw> &draws, Rect rect, slice<Scalar> intervals) {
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

auto DiagnosticsOverlay::fill_rss_entries(const rstd::process::ResidentMemory &memory,
                                          MemoryEntry (&entries)[rss_entries_]) -> bool {
    if (!memory.breakdown)
        return false;
    const auto &breakdown = *memory.breakdown;
    const auto private_color = Color::from_srgba8(0x70, 0xcf, 0xb3).unwrap();
    const auto file_color = Color::from_srgba8(0x72, 0xb7, 0xf0).unwrap();
    const auto shared_color = Color::from_srgba8(0xe9, 0xad, 0x72).unwrap();
    if (breakdown.is_Linux()) {
        const auto &counts = breakdown.as_Linux();
        entries[0] = { "Anon"_str, counts.anonymous_bytes.to_primitive(), private_color };
        entries[1] = { "File"_str, counts.file_bytes.to_primitive(), file_color };
        entries[2] = { "Shmem"_str, counts.shared_memory_bytes.to_primitive(), shared_color };
    } else if (breakdown.is_Windows()) {
        entries[0] = { "Private"_str, breakdown.as_Windows().private_bytes.to_primitive(), private_color };
    } else if (breakdown.is_Darwin()) {
        const auto &counts = breakdown.as_Darwin();
        entries[0] = { "Internal"_str, counts.internal_bytes.to_primitive(), private_color };
        entries[1] = { "External"_str, counts.external_bytes.to_primitive(), file_color };
        entries[2] = { "Reusable"_str, counts.reusable_bytes.to_primitive(), shared_color };
    }

    auto remaining = memory.total_bytes.to_primitive();
    for (const auto &entry : entries) {
        if (entry.bytes > remaining)
            return false;
        remaining -= entry.bytes;
    }
    if (breakdown.is_Windows())
        entries[1] = { "Shareable"_str, remaining, shared_color };
    else if (breakdown.is_Darwin())
        entries[3] = { "Unclassified"_str, remaining, Color::from_srgba8(0x87, 0x90, 0x9d).unwrap() };
    else if (remaining)
        return false;
    return true;
}

void DiagnosticsOverlay::draw_text(MemoryVector<FrameDraw> &draws, Option<TextLayout> &cache, ref<str> value, Rect bounds,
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

void DiagnosticsOverlay::draw_memory_breakdown(MemoryVector<FrameDraw> &draws, Rect rect, slice<MemoryEntry> entries,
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
        const auto value = memory_legend_value(bytes, category.estimated);
        auto &layout = rows[index.to_primitive()];
        draw_text(draws, layout.label, category.label, { x + legend_inset, y, value_x - x - legend_inset - memory_gap, row_height }, label_color, TextAlignment::Left, legend_font);
        draw_text(draws, layout.value, value.as_str(), { value_x, y, cell_value_width, row_height }, value_color, TextAlignment::Right, legend_font);
        ++cell;
    }
}

auto DiagnosticsOverlay::draw(const SurfaceInfo &surface, Insets insets, const DiagnosticSample &sample)
    -> MemoryVector<FrameDraw> {
    MemoryVector<FrameDraw> draws { memory_allocator(MemoryKind::FramePlan) };
    const auto base_height = 2 * padding + header_height + chart_gap + chart_height + rows_gap + row_count_ * row_height;
    const auto available_width = surface.logical_size.width - insets.left - insets.right - 2 * margin;
    const auto available_height = surface.logical_size.height - insets.top - insets.bottom - 2 * margin;
    if (available_width < min_width || available_height < base_height)
        return draws;
    static_assert(sizeof(memory_categories) / sizeof(MemoryCategory) == memory_categories_);
    const auto *gpu_breakdown = sample.gpu_memory && sample.gpu_memory->breakdown ? &*sample.gpu_memory->breakdown : nullptr;
    const auto swapchain_bytes = sample.gpu_memory ? sample.gpu_memory->swapchain_pixel_bytes : 0;
    const auto gpu_bytes = (gpu_breakdown ? gpu_breakdown->block_bytes : 0) + swapchain_bytes;
    unsigned gpu_categories = swapchain_bytes != 0;
    if (gpu_breakdown && gpu_breakdown->block_bytes)
        for (const auto &category : memory_categories)
            gpu_categories += gpu_breakdown->*category.bytes != 0;
    Serial live_bytes {};
    auto ram_areas = sample.memory;
    for (const auto &area : ram_areas.areas)
        live_bytes += area.live_bytes;
    auto mapped_bytes = ram_areas.mapped_bytes;
    Serial shared_pool_free_bytes {}, estimated_pool_free_bytes {};
    constexpr usize built_in_ram_entries { sizeof(ram_categories) / sizeof(RamCategory) };
    ram_entries_.resize_with(built_in_ram_entries, [] {
        return MemoryEntry {};
    });
    static const Color application_colors[] {
        Color::from_srgba8(0xef, 0xa4, 0x70).unwrap(),
        Color::from_srgba8(0x80, 0xd3, 0xbf).unwrap(),
        Color::from_srgba8(0xc2, 0xa5, 0xe9).unwrap(),
    };
    for (usize index {}; index < sample.application_ram.len(); ++index) {
        const auto &area = sample.application_ram[index];
        auto bytes = area.live_bytes();
        if (const auto kind = area.vui_kind()) {
            if (unsigned(*kind) >= unsigned(MemoryKind::Count))
                continue;
            auto &source = ram_areas.areas[unsigned(*kind)].live_bytes;
            bytes = min(bytes, source);
            source -= bytes;
        } else {
            const auto mapped = area.mapped_bytes();
            live_bytes += bytes;
            mapped_bytes += mapped;
            if (const auto pool_free = area.shared_pool_free_bytes())
                shared_pool_free_bytes += *pool_free;
            else
                estimated_pool_free_bytes += mapped - min(mapped, bytes);
        }
        ram_entries_.push({ area.label(), bytes, application_colors[index.to_primitive() % 3] });
    }
    usize ram_index {};
    for (const auto &category : ram_categories) {
        Serial bytes {};
        for (const auto kind : category.kinds)
            bytes += ram_areas.areas[unsigned(kind)].live_bytes;
        ram_entries_[ram_index++] = {
            category.label,
            bytes,
            Color::from_srgba8(category.red, category.green, category.blue).unwrap()
        };
    }
    const auto discarded = min(sample.memory.heap_discarded_free_bytes,
                               min(sample.memory.heap_free_bytes, sample.memory.mapped_bytes));
    const auto heap_free_bytes = sample.memory.heap_free_bytes - discarded;
    const auto pool_free_bytes =
        sample.memory.pool_free_bytes + heap_free_bytes + shared_pool_free_bytes + estimated_pool_free_bytes;
    ram_entries_.push({ "Pool free"_str, pool_free_bytes, Color::from_srgba8(0x62, 0x6e, 0x81).unwrap(), estimated_pool_free_bytes != 0 });
    Option<Serial> anonymous_total;
    if (sample.resident_memory && sample.resident_memory->breakdown && sample.resident_memory->breakdown->is_Linux()) {
        const auto &memory = *sample.resident_memory;
        const auto rss = memory.breakdown->as_Linux().anonymous_bytes;
        const auto swap = memory.anonymous_swap_bytes ? *memory.anonymous_swap_bytes : u64();
        anonymous_total = Some(Serial(rss.saturating_add(swap).to_primitive()));
    }
    auto ram_bar_bytes = live_bytes + pool_free_bytes;
    if (anonymous_total) {
        // Even after excluding discarded pages, mappings can still include untouched pages.
        const auto other_bytes = *anonymous_total - min(*anonymous_total, mapped_bytes - discarded);
        ram_entries_.push({ "Other"_str, other_bytes, Color::from_srgba8(0x87, 0x90, 0x9d).unwrap(), true });
        ram_bar_bytes = max(*anonymous_total, ram_bar_bytes + other_bytes);
    }
    unsigned ram_categories_shown {};
    for (const auto &entry : ram_entries_.as_slice())
        ram_categories_shown += entry.bytes != 0;
    MemoryEntry rss_entries[rss_entries_] {};
    unsigned rss_categories_shown {};
    if (sample.resident_memory && fill_rss_entries(*sample.resident_memory, rss_entries))
        for (const auto &entry : rss_entries)
            rss_categories_shown += entry.bytes != 0;
    const auto legend_columns = available_width >= panel_width ? 2u : 1u;
    const auto rss_legend_columns = rss_entries[3].bytes ? 1u : legend_columns;
    auto breakdown_height = [](unsigned categories, unsigned columns) {
        const auto rows = (categories + columns - 1) / columns;
        return 3 * memory_gap + memory_bar_height + rows * row_height;
    };
    auto height = base_height;
    const auto ram_height = breakdown_height(ram_categories_shown, legend_columns);
    const bool show_ram_breakdown = ram_categories_shown && available_height >= height + ram_height;
    if (show_ram_breakdown)
        height += ram_height;
    const auto rss_height = breakdown_height(rss_categories_shown, rss_legend_columns);
    const bool show_rss_breakdown = rss_categories_shown && available_height >= height + rss_height;
    if (show_rss_breakdown)
        height += rss_height;
    const auto gpu_height = breakdown_height(gpu_categories, legend_columns);
    const bool show_gpu_breakdown = gpu_categories && available_height >= height + gpu_height;
    if (show_gpu_breakdown)
        height += gpu_height;
    if (!text_)
        text_ = Some(Box<vectext::SystemTextService>::make(memory_allocator(MemoryKind::Text)));

    const Rect panel { insets.left + margin, surface.logical_size.height - insets.bottom - margin - height, min(available_width, panel_width), height };
    shape(draws, Shape::rounded_rect(panel, 6), Color::from_srgba8(23, 26, 34, 250).unwrap());
    const auto label_color = Color::from_srgba8(181, 191, 202).unwrap();
    const auto value_color = Color::from_srgba8(242, 246, 250).unwrap();
    const auto time_color = Color::from_srgba8(160, 215, 249).unwrap();
    const auto ram_color = Color::from_srgba8(216, 197, 244).unwrap();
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

    constexpr unsigned memory_row = 2, ram_row = 3, rss_row = 4;
    const ref<str> labels[row_count_] {
        "UI / GPU"_str,
        "Items / Batches"_str,
        sample.gpu_memory && sample.gpu_memory->source == GpuMemorySource::Allocator ? "VRAM alloc"_str : "VRAM"_str,
        "RAM"_str,
        "RSS"_str,
    };
    const String values[row_count_] {
        rstd::format("{} / {} ms", time_value(sample.ui_ms).as_str(), time_value(sample.gpu_ms).as_str()),
        rstd::format("{} / {}", integer_value(sample.items).as_str(), integer_value(sample.batches).as_str()),
        memory_overview(sample.gpu_memory),
        ram_overview(live_bytes, mapped_bytes, anonymous_total),
        rss_overview(sample.resident_memory),
    };
    for (unsigned i = 0; i < row_count_; ++i) {
        const auto row_label_width = i == ram_row || i == rss_row ? Scalar(28) : label_width;
        const auto value_x = x + row_label_width + column_gap;
        const auto value_width = width - row_label_width - column_gap;
        draw_text(draws, rows_[i].label, labels[i], { x, y, row_label_width, row_height }, label_color, TextAlignment::Left, row_font);
        draw_text(draws, rows_[i].value, values[i].as_str(), { value_x, y, value_width, row_height }, i == ram_row ? ram_color : value_color, TextAlignment::Right, row_font);
        y += row_height;
        if (i == memory_row && show_gpu_breakdown) {
            MemoryEntry entries[gpu_entries_] {};
            if (gpu_breakdown) {
                for (unsigned index {}; index < memory_categories_; ++index) {
                    const auto &category = memory_categories[index];
                    entries[index] = { category.label, gpu_breakdown->*category.bytes, Color::from_srgba8(category.red, category.green, category.blue).unwrap() };
                }
            }
            entries[memory_categories_] = { "Swapchain"_str, swapchain_bytes, Color::from_srgba8(0xe0, 0x87, 0xb5).unwrap(), true };
            draw_memory_breakdown(draws, { x, y, width, gpu_height }, slice<MemoryEntry>::from_raw_parts(entries, usize(gpu_entries_)), gpu_bytes, legend_columns, memory_rows_);
            y += gpu_height;
        }
        if (i == ram_row && show_ram_breakdown) {
            ram_rows_.resize_with(ram_entries_.len(), [] {
                return Row {};
            });
            draw_memory_breakdown(draws, { x, y, width, ram_height }, ram_entries_.as_slice(), ram_bar_bytes, legend_columns, ram_rows_.as_mut_slice().as_raw_ptr());
            y += ram_height;
        }
        if (i == rss_row && show_rss_breakdown) {
            draw_memory_breakdown(draws, { x, y, width, rss_height }, slice<MemoryEntry>::from_raw_parts(rss_entries, usize(rss_entries_)), sample.resident_memory->total_bytes.to_primitive(), rss_legend_columns, rss_rows_);
        }
    }
    ram_entries_.clear();
    return draws;
}
} // namespace vui::host::detail
