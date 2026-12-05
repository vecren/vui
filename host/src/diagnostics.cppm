module vui.host:diagnostics;
import vui;
import vui.image;
import vui.render;
import rstd;
using namespace rstd::prelude;

namespace vui::host::detail {
struct DiagnosticSample {
    slice<Scalar> frame_intervals_ms {};
    Option<Scalar> ui_ms {}, gpu_ms {};
    Option<Serial> ui_revision {}, render_revision {}, items {}, batches {}, gpu_bytes {};
    bool allocator_memory {};
    ImageLoaderStats image_loader;
    gpu::ImageCacheStats image_cache;
};

class DiagnosticsOverlay {
    static constexpr unsigned max_rows_ = 8;

    Option<Box<vectext::SystemTextService>> text_;
    struct Row {
        Option<TextLayout> label, value;
    } rows_[max_rows_];

    void draw_text(Vec<FrameDraw> &, Option<TextLayout> &, ref<str>, Rect, Color, TextAlignment);

  public:
    auto draw(const SurfaceInfo &, Insets, const DiagnosticSample &) -> Vec<FrameDraw>;
};
} // namespace vui::host::detail
