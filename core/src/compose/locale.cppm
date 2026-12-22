export module vui.compose:locale;
import :callables;
import :compiler;
import :runtime;
import :environment;
import :types;
import vui;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::compose {
enum class LayoutDirection { LeftToRight,
                             RightToLeft };

struct LocaleContext {
    String message_locale { String::make("en"_str) };
    String format_locale { String::make("en"_str) };
    LayoutDirection layout_direction { LayoutDirection::LeftToRight };

    auto clone() const -> LocaleContext { return { message_locale.clone(), format_locale.clone(), layout_direction }; }

    friend auto operator==(const LocaleContext &a, const LocaleContext &b) -> bool {
        return a.message_locale.as_str() == b.message_locale.as_str() &&
               a.format_locale.as_str() == b.format_locale.as_str() && a.layout_direction == b.layout_direction;
    }
};

[[vui::compose]]
auto current_locale() -> LocaleContext;
auto read_locale(CompositionContext &scope) -> LocaleContext;
auto with_locale(LocaleContext locale, Element content) -> Element;
auto with_locale(LocaleContext locale, Content content) -> Element;
}

namespace vui::compose {
auto layout_direction_rtl(const CompositionEnvironment &, Option<LocalRead> &) -> bool;
}

export extern template struct vui::compose::compiler::NamedCall<&vui::compose::current_locale>;
