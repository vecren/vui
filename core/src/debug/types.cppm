export module vui.debug:types;
import vui;
import rstd;
using namespace rstd::prelude;

namespace vui::debug {
enum class Tool { Snapshot,
                  Wait,
                  Act,
                  Inspect };
struct Selector {
    Option<SemanticsRole> role;
    Option<String> label;
    Serial ref {};
};
struct Match {
    Selector target;
    Option<Selector> within;
    Option<SemanticsPosition> position;
};
struct Condition {
    Match match;
    unsigned count { 1 };
    Option<bool> enabled, focused, checked, selected, expanded, indeterminate, has_progress;
    Option<SemanticsAction> has_action, lacks_action;
    Option<String> value;
};
struct Command {
    Tool tool {};
    Serial window {}, ref {}, cursor {}, after {};
    unsigned timeout_ms {}, limit { 128 };
    Match match;
    Vec<Condition> expect;
    SemanticsAction action {};
    Option<SemanticsPosition> position;
};
struct Item {
    Serial ref {}, parent {}, object {};
    Rect bounds;
    SemanticsProperties properties;
    bool enabled {}, focused {};
};
struct Visual {
    Serial object {}, parent {};
    Rect bounds;
    bool visible {}, enabled {};
    String reason;
    Rect layout_rect;
    Option<Rect> layout_slot;
    bool hit_test_visible {};
    Option<LayoutMeasurement> measurement;
};
enum class Dispatch { NotStarted,
                      Handled,
                      Rejected,
                      Unknown };
struct Reply {
    String error;
    Serial window {}, sample {}, revision {}, generation {}, cursor {}, barrier {};
    Size size;
    Vec<Item> nodes;
    Vec<Visual> layout;
    Option<FrameIdentity> frame;
    unsigned matched {};
    bool truncated {}, inspection {};
    Dispatch dispatch {};
};
}
