module vui.compose;
import :locale;
import :compiler;
import :runtime;
import :environment;
import :inputs;
import :lifecycle;
using namespace rstd::prelude;

namespace vui::compose {
namespace {
auto locale_local() -> const CompositionLocal<StableValue<LocaleContext>> & {
    static const CompositionLocal<StableValue<LocaleContext>> local { StableValue { LocaleContext {} } };
    return local;
}
}

auto layout_direction_rtl(const CompositionEnvironment &environment, Option<LocalRead> &read) -> bool {
    return environment.observe(locale_local(), read).value().value.layout_direction == LayoutDirection::RightToLeft;
}

auto read_locale(CompositionContext &scope) -> LocaleContext {
    return require(scope.read(locale_local())).value().value.clone();
}

auto current_locale() -> LocaleContext {
    return read_locale(*compiler::context());
}

auto with_locale(LocaleContext locale, Element content) -> Element {
    return provide({ locale_local().provides(StableValue { rstd::move(locale) }) }, rstd::move(content));
}

auto with_locale(LocaleContext locale, Content content) -> Element {
    return provide({ locale_local().provides(StableValue { rstd::move(locale) }) }, rstd::move(content));
}
}

template struct vui::compose::compiler::NamedCall<&vui::compose::current_locale>;
