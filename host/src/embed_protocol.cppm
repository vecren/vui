export module vui.host:embed_protocol;
import rstd;

// Wire format between an embedding process and a vui application drawing offscreen.
// Each message is one SOCK_SEQPACKET packet in host byte order. Unknown types are ignored.
export namespace vui::host::embed {
inline constexpr rstd::uint32_t protocol_version = 1;
inline constexpr rstd::uint32_t max_buffers = 4;

enum class Message : rstd::uint32_t {
    // Embedder to application.
    Configure = 1,
    Pointer = 2,
    Key = 3,
    Focus = 4,
    Release = 5,
    Close = 6,
    // Application to embedder.
    Buffers = 64,
    Frame = 65,
    Cursor = 66,
    TextInput = 67,
};

inline constexpr rstd::uint32_t modifier_shift = 1, modifier_control = 2, modifier_alt = 4, modifier_meta = 8;

enum class PointerAction : rstd::uint32_t {
    Move,
    Down,
    Up,
    Enter,
    Leave,
    Wheel,
};

// Buttons use the X11 numbering: 1 primary, 2 middle, 3 secondary, 8 back, 9 forward.
enum class WheelUnit : rstd::uint32_t {
    Lines,
    Pixels,
};

// Logical size in surface coordinates; scale is in 1/120 steps, as in fractional-scale-v1.
struct Configure {
    Message type { Message::Configure };
    rstd::uint32_t version { protocol_version };
    rstd::uint32_t width {}, height {};
    rstd::uint32_t scale_120 { 120 };
};
// Positions are logical coordinates relative to the embedded area.
struct Pointer {
    Message type { Message::Pointer };
    PointerAction action {};
    rstd::uint32_t button {};
    rstd::uint32_t modifiers {};
    float x {}, y {};
    float delta_x {}, delta_y {};
    WheelUnit unit {};
};
// keysym is an XKB keysym. text is the UTF-8 the key produced, already composed by the embedder.
struct Key {
    Message type { Message::Key };
    rstd::uint32_t pressed {};
    rstd::uint32_t keysym {};
    rstd::uint32_t modifiers {};
    rstd::uint32_t repeat {};
    rstd::uint32_t text_length {};
    char text[32] {};
};
struct Focus {
    Message type { Message::Focus };
    rstd::uint32_t focused {};
};
// Returns a buffer after the embedder no longer reads it.
struct Release {
    Message type { Message::Release };
    rstd::uint32_t generation {};
    rstd::uint32_t slot {};
};
struct Close {
    Message type { Message::Close };
};

// Carries one DMA-BUF descriptor per buffer as SCM_RIGHTS, in slot order. A new generation
// replaces every earlier buffer; frames and releases name their generation.
struct Buffers {
    Message type { Message::Buffers };
    rstd::uint32_t generation {};
    rstd::uint32_t count {};
    rstd::uint32_t width {}, height {};
    // DRM fourcc and modifier of every buffer. Pixels are premultiplied and sRGB encoded.
    rstd::uint32_t fourcc {};
    rstd::uint64_t modifier {};
    rstd::uint32_t offset[max_buffers] {};
    rstd::uint32_t stride[max_buffers] {};
    rstd::uint64_t size[max_buffers] {};
};
// The GPU finished the frame before this message was sent. The slot stays with the embedder
// until it sends Release.
struct Frame {
    Message type { Message::Frame };
    rstd::uint32_t generation {};
    rstd::uint32_t slot {};
    rstd::uint32_t reserved {};
    rstd::uint64_t serial {};
};
enum class CursorShape : rstd::uint32_t {
    Default,
    Grab,
    Grabbing,
    PointingHand,
};
struct Cursor {
    Message type { Message::Cursor };
    CursorShape shape {};
};
// Tells the embedder whether a text field has focus, so it can enable an input method.
struct TextInput {
    Message type { Message::TextInput };
    rstd::uint32_t active {};
    float x {}, y {}, width {}, height {};
};
} // namespace vui::host::embed
