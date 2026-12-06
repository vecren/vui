module vui.host:diagnostics;
import vui;
import vui.render;
import rstd;
using namespace rstd::prelude;

namespace vui::host::detail {
inline constexpr usize diagnostic_history_capacity { 64 };

struct DiagnosticSample {
    slice<Scalar> frame_intervals_ms {};
    Option<Scalar> ui_ms {}, gpu_ms {};
    Option<Serial> items {}, batches {};
    Option<vrento::vulkan::GpuMemoryUsage> gpu_memory;
    MemoryStats memory;
    Option<Serial> anonymous_rss_bytes;
};

class DiagnosticsOverlay {
    static constexpr unsigned row_count_ = 4;
    static constexpr unsigned memory_categories_ = 6;
    static constexpr unsigned gpu_entries_ = memory_categories_ + 1;
    static constexpr unsigned ram_categories_ = unsigned(MemoryKind::Count);
    static constexpr unsigned ram_entries_ = ram_categories_ + 1;

    Option<Box<vectext::SystemTextService>> text_;
    Option<TextLayout> fps_, fps_unit_, frame_time_;
    struct Row {
        Option<TextLayout> label, value;
    } rows_[row_count_];
    Row memory_rows_[gpu_entries_];
    Row ram_rows_[ram_entries_];
    struct MemoryEntry {
        ref<str> label;
        Serial bytes;
        Color color;
        bool estimated {};
    };

    void draw_text(Vec<FrameDraw> &, Option<TextLayout> &, ref<str>, Rect, Color, TextAlignment, Scalar size,
                   bool bold = false);
    void draw_memory_breakdown(Vec<FrameDraw> &, Rect, slice<MemoryEntry>, Serial total, unsigned columns, Row *);

  public:
    auto draw(const SurfaceInfo &, Insets, const DiagnosticSample &) -> Vec<FrameDraw>;
};
} // namespace vui::host::detail
