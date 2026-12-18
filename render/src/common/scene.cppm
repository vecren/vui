export module vui.render:common.scene;
import vui;
import rstd;

using namespace rstd::prelude;

export namespace vui::canvas {
inline constexpr Index tile_size = 16;
inline constexpr Index max_depth = 8;

enum class ErrorKind { Invalid, Unsupported, Limit, Text };
struct Error {
    ErrorKind kind;
    Index pass {}, draw {};
};

class Scene {
    Vec<Index> words_;
    explicit Scene(Vec<Index> words) : words_(rstd::move(words)) {}

    friend auto encode(const FramePlan &) -> Result<Scene, Error>;

  public:
    auto size() const -> PixelSize {
        return words_.is_empty() ? PixelSize {} : PixelSize { words_[usize()], words_[usize(1)] };
    }
    auto words() const -> slice<Index> { return words_.as_slice(); }
};

struct Pixels {
    Index width {}, height {};
    Vec<unsigned char> rgba;
    auto into_image(Scalar density = 1) && -> Result<ImageData, ImageError> {
        return ImageData::rgba8_srgb_owned(width, height, rstd::bytes::Bytes::from_vec(rstd::move(rgba)), density);
    }
};

auto plan(DisplayList list, SurfaceInfo target, Color current = { 0, 0, 0, 1 }) -> Result<FramePlan, Error>;
auto encode(const FramePlan &frame) -> Result<Scene, Error>;
auto encode(DisplayList list, SurfaceInfo target, Color current = { 0, 0, 0, 1 }) -> Result<Scene, Error>;
} // namespace vui::canvas
