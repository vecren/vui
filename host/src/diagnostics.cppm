export module vui.host:diagnostics;
import vui;
import vui.render;
import rstd;
using namespace rstd::prelude;

export namespace vui::host {
class DiagnosticRamArea {
    String label_;
    Serial live_bytes_, mapped_bytes_;
    Option<MemoryKind> vui_kind_;
    Option<Serial> shared_pool_free_bytes_;

    DiagnosticRamArea(String label, Serial live_bytes, Serial mapped_bytes, Option<MemoryKind> vui_kind,
                      Option<Serial> shared_pool_free_bytes = {})
        : label_(rstd::move(label)), live_bytes_(live_bytes), mapped_bytes_(mapped_bytes), vui_kind_(vui_kind),
          shared_pool_free_bytes_(shared_pool_free_bytes) {}

  public:
    // Both byte counts are outside Vui's memory_stats().
    static auto independent(String label, Serial live_bytes, Serial mapped_bytes) -> DiagnosticRamArea {
        return DiagnosticRamArea(rstd::move(label), live_bytes, mapped_bytes, None());
    }
    // Adds a distinct pool backed by the heap whose mappings memory_stats() already includes.
    static auto from_shared_heap(String label, const rstd::alloc::PoolStatistics &pool) -> DiagnosticRamArea {
        return DiagnosticRamArea(rstd::move(label), Serial(pool.live_bytes.to_primitive()), 0, None(),
                                 Some(Serial(pool.free_bytes().to_primitive())));
    }
    // Attributes a portion of memory_allocator(kind)'s existing live bytes.
    static auto from_vui(String label, MemoryKind kind, Serial live_bytes) -> DiagnosticRamArea {
        return DiagnosticRamArea(rstd::move(label), live_bytes, 0, Some(kind));
    }

    auto label() const -> ref<str> { return label_.as_str(); }
    auto live_bytes() const -> Serial { return live_bytes_; }
    auto mapped_bytes() const -> Serial { return mapped_bytes_; }
    auto vui_kind() const -> Option<MemoryKind> { return vui_kind_; }
    auto shared_pool_free_bytes() const -> Option<Serial> { return shared_pool_free_bytes_; }
};
using DiagnosticRamSource = Box<dyn<rstd::Fn<Vec<DiagnosticRamArea>()>>>;
}

namespace vui::host::detail {
inline constexpr usize diagnostic_history_capacity { 64 };

struct DiagnosticSample {
    slice<Scalar> frame_intervals_ms {};
    Option<Scalar> ui_ms {}, gpu_ms {};
    Option<Serial> items {}, batches {};
    Option<vrento::vulkan::GpuMemoryUsage> gpu_memory;
    MemoryStats memory;
    Option<rstd::process::ResidentMemory> resident_memory;
    slice<DiagnosticRamArea> application_ram {};
};

class DiagnosticsOverlay {
    static constexpr unsigned row_count_ = 5;
    static constexpr unsigned memory_categories_ = 7;
    static constexpr unsigned gpu_entries_ = memory_categories_ + 1;
    static constexpr unsigned rss_entries_ = 4;

    Option<Box<vectext::SystemTextService>> text_;
    Option<TextLayout> fps_, fps_unit_, frame_time_;
    struct Row {
        Option<TextLayout> label, value;
    } rows_[row_count_];
    Row memory_rows_[gpu_entries_];
    Vec<Row> ram_rows_;
    Row rss_rows_[rss_entries_];
    struct MemoryEntry {
        ref<str> label;
        Serial bytes;
        Color color;
        bool estimated {};
    };
    MemoryVector<MemoryEntry> ram_entries_ { memory_allocator(MemoryKind::Host) };

    static auto fill_rss_entries(const rstd::process::ResidentMemory &, MemoryEntry (&)[rss_entries_]) -> bool;
    void draw_text(MemoryVector<FrameDraw> &, Option<TextLayout> &, ref<str>, Rect, Color, TextAlignment, Scalar size,
                   bool bold = false);
    void draw_memory_breakdown(MemoryVector<FrameDraw> &, Rect, slice<MemoryEntry>, Serial total, unsigned columns, Row *);

  public:
    auto draw(const SurfaceInfo &, Insets, const DiagnosticSample &) -> MemoryVector<FrameDraw>;
};
} // namespace vui::host::detail
