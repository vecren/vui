module vui.host:platform.linux.chrome;
import :window;

namespace vui::host::detail {
using namespace rstd::prelude;

class CaptionGesture {
    struct Click {
        Point position;
        rstd::uint32_t time;
    };
    Option<Point> press_;
    Option<Click> click_;

    static auto nearby(Point from, Point to) -> bool {
        constexpr Scalar threshold = 5;
        const auto dx = from.x - to.x, dy = from.y - to.y;
        return dx * dx + dy * dy < threshold * threshold;
    }

  public:
    auto pending() const -> bool { return bool(press_); }
    void press(Point position) { press_ = Some(position); }
    void cancel() {
        press_ = None();
        click_ = None();
    }

    auto drag(Point position) -> Option<Point> {
        if (!press_ || nearby(*press_, position))
            return None();
        const auto origin = *press_;
        cancel();
        return Some(Point(origin));
    }

    auto release(Point position, rstd::uint32_t time, bool over_caption) -> bool {
        constexpr rstd::uint32_t double_click_ms = 400;
        if (!press_)
            return false;
        const auto origin = *press_;
        press_ = None();
        if (!over_caption || !nearby(origin, position)) {
            click_ = None();
            return false;
        }
        if (click_ && nearby(click_->position, position) && rstd::uint32_t(time - click_->time) <= double_click_ms) {
            click_ = None();
            return true;
        }
        click_ = Some(Click { position, time });
        return false;
    }
};

enum ChromeEdge : unsigned { ChromeTop = 1,
                             ChromeBottom = 2,
                             ChromeLeft = 4,
                             ChromeRight = 8 };

inline constexpr SurfaceShadow active_client_shadow { .offset_y = 4.5, .sigma = 6.75, .spread = 1.5, .opacity = .5 };

auto client_shadow(ClientShadow style, bool active) -> SurfaceShadow {
    constexpr SurfaceShadow inactive { .offset_y = 3, .sigma = 4.5, .spread = 3, .opacity = .2 };
    auto shadow = active ? active_client_shadow : inactive;
    if (style == ClientShadow::Subtle)
        shadow.opacity *= .65;
    return shadow;
}

auto chrome_resize_edges(Point position, Size size) -> unsigned {
    const auto horizontal = size.width < 12 ? size.width / 2 : Scalar(6);
    const auto vertical = size.height < 12 ? size.height / 2 : Scalar(6);
    unsigned edges {};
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
