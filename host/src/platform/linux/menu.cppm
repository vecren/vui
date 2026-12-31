module vui.host:platform.linux.menu;
import :desktop;
import vui;
import rstd;
using namespace rstd::prelude;

namespace vui::host::detail {
class LinuxMenu {
    struct Row {
        Serial id;
        bool checked;
        int top, height;
        Vec<u8> mask;
    };
    Serial request_ {}, action_ {};
    bool done_ {};
    Index width_ {}, height_ {}, scale_ { 1 };
    int content_ {}, offset_ {}, selected_ { -1 }, pressed_ { -1 };
    Vec<Row> rows_;
    Vec<rstd::uint32_t> pixels_;
    auto hit(Point p) const -> int;
    void select(int from, int step);
    void draw();

  public:
    auto open(Serial request, const NativeMenu &menu, Index max_height, Index scale = 1) -> DesktopResult;
    auto width() const -> Index { return width_; }
    auto height() const -> Index { return height_; }
    auto pixels() const -> slice<rstd::uint32_t> { return pixels_.as_slice(); }
    auto input(const InputEvent &event) -> bool;
    auto done() const -> bool { return done_; }
    void cancel() { done_ = true; }
    auto take_result() -> DesktopEvent { return DesktopEvent::MenuAction(request_, action_); }
};
}
