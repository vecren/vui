export module vui:paint.path_clip;
import :paint.path;
import :types;

using namespace rstd::prelude;

export namespace vui {
enum class PathClipKind { Empty,
                          Path,
                          Union,
                          Intersect };

class PathClip {
    struct Data;
    Option<rstd::sync::Arc<Data>> data_;

    PathClip();
    explicit PathClip(rstd::sync::Arc<Data> data);
    static auto combine(PathClipKind kind, PathClip left, PathClip right) -> Result<PathClip, UiError>;

  public:
    static constexpr Index max_nodes = 128;
    static constexpr Index max_depth = 16;

    PathClip(const PathClip &);
    auto operator=(const PathClip &) -> PathClip &;
    PathClip(PathClip &&) noexcept;
    auto operator=(PathClip &&) noexcept -> PathClip &;
    ~PathClip();

    static auto empty() -> PathClip;
    static auto path(Path value, PathFillRule rule = PathFillRule::NonZero, Transform transform = {})
        -> Result<PathClip, UiError>;
    static auto unite(PathClip left, PathClip right) -> Result<PathClip, UiError>;
    static auto intersect(PathClip left, PathClip right) -> Result<PathClip, UiError>;

    auto kind() const -> PathClipKind;
    auto bounds() const -> Rect;
    // Geometry, fill rule and its transform are available on path leaves.
    auto geometry() const -> const Path &;
    auto rule() const -> PathFillRule;
    auto transform() const -> Transform;
    // The two operands are available on union and intersection nodes.
    auto left() const -> const PathClip &;
    auto right() const -> const PathClip &;
    auto same_content(const PathClip &other) const -> bool;
};
} // namespace vui
