module vui.host:platform.linux.chrome;
import :window;

namespace vui::host::detail {
enum ChromeEdge : unsigned { ChromeTop = 1, ChromeBottom = 2, ChromeLeft = 4, ChromeRight = 8 };

auto chrome_resize_edges(Point position, Size size) -> unsigned {
    const auto horizontal = size.width < 12 ? size.width / 2 : Scalar(6);
    const auto vertical = size.height < 12 ? size.height / 2 : Scalar(6);
    unsigned edges{};
    if (position.x < horizontal)
        edges |= ChromeLeft;
    else if (position.x >= size.width - horizontal)
        edges |= ChromeRight;
    if (position.y < vertical)
        edges |= ChromeTop;
    else if (position.y >= size.height - vertical)
        edges |= ChromeBottom;
    return edges;
}
} // namespace vui::host::detail
