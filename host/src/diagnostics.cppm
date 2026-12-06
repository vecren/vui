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
    Option<Serial> ui_revision {}, render_revision {}, items {}, batches {};
    Option<vrento::vulkan::GpuMemoryUsage> gpu_memory;
    ImageMemoryStats image_memory;
    gpu::ImageCacheStats image_cache;
};

class DiagnosticsOverlay {
    static constexpr unsigned max_rows_ = 7;
    static constexpr unsigned memory_categories_ = 6;
    static constexpr unsigned image_categories_ = unsigned(ImageMemoryKind::Count);

    Option<Box<vectext::SystemTextService>> text_;
    Option<TextLayout> fps_, fps_unit_, frame_time_;
    struct Row {
        Option<TextLayout> label, value;
    } rows_[max_rows_];
    Row memory_rows_[memory_categories_];
    Row image_rows_[image_categories_], image_mapped_, image_idle_;
    struct MemoryEntry {
        ref<str> label;
        Serial bytes;
        Color color;
    };

    void draw_text(Vec<FrameDraw> &, Option<TextLayout> &, ref<str>, Rect, Color, TextAlignment, Scalar size,
                   bool bold = false);
    void draw_memory_breakdown(Vec<FrameDraw> &, Rect, slice<MemoryEntry>, Serial total, unsigned columns, Row *);

  public:
    auto draw(const SurfaceInfo &, Insets, const DiagnosticSample &) -> Vec<FrameDraw>;
};
} // namespace vui::host::detail
