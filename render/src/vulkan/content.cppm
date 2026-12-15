export module vui.render:vulkan.content;
import vui;
export import vrento;
using namespace rstd::prelude;

export namespace vui::gpu {
class NativeTextureFrame {
    vrento::texture::TextureViewRef view_;
    TextureFrameInfo info_;
    NativeTextureFrame(vrento::texture::TextureViewRef view, TextureFrameInfo info)
        : view_(rstd::move(view)), info_(info) {}

  public:
    auto native() const -> const vrento::texture::TextureViewRef & { return view_; }
    auto info() const -> TextureFrameInfo { return view_.valid() ? info_ : TextureFrameInfo {}; }
    auto concurrent_read() const -> bool { return true; }
    static auto get(const TextureFrame &frame [[clang::lifetimebound]]) -> const NativeTextureFrame *;
    static auto wrap(vrento::texture::TextureViewRef view, TextureFrameInfo info) -> Result<TextureFrame, ContentError>;
};
} // namespace vui::gpu
