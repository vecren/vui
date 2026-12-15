# Vui

Vui is a declarative UI framework for C++. Write components as functions marked
with `[[vui::compose]]`. When state changes, Vui recomposes the components that
read it.

```cpp
import rstd;
import vui.compose;

namespace cx = vui::compose;

[[vui::compose]]
auto Counter() -> cx::Element {
    auto count = cx::state(0);
    auto label = rstd::format("Count {}", count.get());
    return cx::button(label, [count] {
        return count.update([](int value) { return value + 1; });
    });
}
```

See the [C++ counter](examples/composition/) and [widget gallery](examples/gallery/).
The optional `js` feature also supports [JSX](js/examples/counter.jsx) and
[TSX](js/examples/counter.tsx) through VecJS.

Licensed under [MIT](LICENSE-MIT) or [Apache-2.0](LICENSE-APACHE).
