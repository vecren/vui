export module vui:cpu;
import :frame.types;
import :memory;
import :paint.path;
import :paint.display_list;
import :types;
import rstd;

export namespace vui::cpu {
struct PathOptions {
    // Maps path coordinates directly to target pixels.
    Transform transform;
    PathFillRule rule { PathFillRule::NonZero };
    // Selects the stroke outline instead of the fill.
    rstd::Option<PathStroke> stroke;
};

enum class ErrorKind { InvalidTransform,
                       InvalidFillRule,
                       InvalidStroke,
                       InvalidColor,
                       Unsupported,
                       Limit };

struct Limit {
    rstd::ref<rstd::str> name;
    Scalar actual, maximum;
};

struct Error {
    ErrorKind kind;
    rstd::Option<Limit> limit;
};

constexpr Serial max_pixels = 16 * 1024 * 1024;
constexpr Serial max_edge_samples = 16 * 1024 * 1024;

class Coverage {
    PixelSize size_;
    MemoryVector<rstd::uint8_t> samples_;
    Coverage(PixelSize size, MemoryVector<rstd::uint8_t> samples) : size_(size), samples_(rstd::move(samples)) {}

    friend auto rasterize(const Path &, PixelSize, const PathOptions &) -> rstd::Result<Coverage, Error>;

  public:
    static constexpr Index samples_per_pixel = 16;

    auto size() const -> PixelSize { return size_; }
    // Top-to-bottom, tightly packed sample counts in [0, samples_per_pixel].
    auto samples() const -> rstd::slice<rstd::uint8_t> { return samples_.as_slice(); }
};

auto rasterize(const Path &path, PixelSize size, const PathOptions &options = {}) -> rstd::Result<Coverage, Error>;

class Surface {
    PixelSize size_;
    MemoryVector<Color> pixels_;
    Surface(PixelSize size, MemoryVector<Color> pixels) : size_(size), pixels_(rstd::move(pixels)) {}

  public:
    Surface(Surface &&other) noexcept;
    auto operator=(Surface &&other) noexcept -> Surface &;

    static auto create(PixelSize size) -> rstd::Result<Surface, Error>;
    // Solid paths with transforms and normal opacity groups. Other drawing operations fail.
    static auto render_paths(const DisplayList &, PixelSize) -> rstd::Result<Surface, Error>;
    auto size() const -> PixelSize { return size_; }
    // Top-to-bottom, tightly packed linear premultiplied RGBA.
    auto pixels() const -> rstd::slice<Color> { return pixels_.as_slice(); }
    auto clear() -> void;
    // Composites a solid premultiplied color over the existing pixels.
    auto draw_path(const Path &path, Color color, const PathOptions &options = {}) -> rstd::Result<rstd::empty, Error>;
};
} // namespace vui::cpu
