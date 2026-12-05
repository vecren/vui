module vui.host:diagnostics;
import vui;
import rstd;
using namespace rstd::prelude;

namespace vui::host::detail {
struct DiagnosticSample {
    slice<Scalar> frame_intervals_ms {};
    Option<Scalar> ui_ms {}, gpu_ms {};
    Option<Serial> ui_revision {}, render_revision {}, items {}, batches {}, gpu_bytes {};
    bool allocator_memory {};
};

class DiagnosticsOverlay {
    static constexpr unsigned row_count_ = 5;

    Option<Box<vectext::SystemTextService>> text_;
    struct Row {
        Option<TextLayout> label, value;
    } rows_[row_count_];

    void draw_text(Vec<FrameDraw> &, Option<TextLayout> &, ref<str>, Rect, Color, TextAlignment);

  public:
    auto draw(const SurfaceInfo &, Insets, const DiagnosticSample &) -> Vec<FrameDraw>;
};
} // namespace vui::host::detail
