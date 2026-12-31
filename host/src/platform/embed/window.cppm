module vui.host:platform.embed.window;
import :platform.embed.output;
import :platform.input.queue;
import vui.render;
import rstd;

namespace vui::host::detail {
using namespace rstd::prelude;

// A window whose pixels another process shows. The embedder sends size, scale and input over
// a Unix socket and receives DMA-BUF frames through the EmbedOutput sharing the same link.
class EmbeddedWindow {
    Option<rstd::sync::Arc<EmbedLink>> link_;
    InputQueue input_;
    Serial dropped_input_ {}, revision_ {}, sample_clock_ { new_session() };
    Size logical_size_ {};
    Scalar scale_ { 1 };
    Option<Serial> text_session_;
    Option<CursorShape> cursor_;
    bool configured_ {}, close_requested_ {}, pointer_inside_ {};

    void emit(InputEvent input);
    void receive(const void *data, usize size);
    void configure(rstd::uint32_t width, rstd::uint32_t height, rstd::uint32_t scale_120);

  public:
    EmbeddedWindow() = default;
    EmbeddedWindow(const EmbeddedWindow &) = delete;
    auto operator=(const EmbeddedWindow &) -> EmbeddedWindow & = delete;
    auto open(const char *socket) -> bool;
    void deactivate();
    auto link() const -> Option<rstd::sync::Arc<EmbedLink>> {
        return link_ ? Some(link_->clone()) : None<rstd::sync::Arc<EmbedLink>>();
    }
    auto wait_for_events(Index milliseconds, int wake_fd, bool redraw, int runtime_fd = -1) -> Result<empty, gpu::Error>;
    auto configured() const -> bool { return configured_; }
    auto revision() const -> Serial { return revision_; }
    auto close_requested() const -> bool { return close_requested_; }
    auto take_input() -> Vec<InputEvent> { return input_.take(); }
    auto take_dropped_input() -> Serial { return rstd::exchange(dropped_input_, Serial {}); }
    auto surface_info() const -> SurfaceInfo;
    auto logical_size() const -> Option<Size> {
        if (!configured_)
            return None<Size>();
        return Some(Size(logical_size_));
    }
    auto buffer_extent() const -> VkExtent2D;
    void set_pointer_cursor(Option<PointerCursorState> state);
    auto set_text_input(Option<TextInputState> state) -> NativeTextInputResult;
};
} // namespace vui::host::detail
