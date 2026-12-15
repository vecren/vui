module vui.compose;
import :locale;
import :compiler;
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

auto current_locale() -> LocaleContext {
    return snapshot(locale_local()).value().value.clone();
}

auto with_locale(LocaleContext locale, Element content) -> Element {
    return provide({ locale_local().provides(StableValue { rstd::move(locale) }) }, rstd::move(content));
}

auto with_locale(LocaleContext locale, Content content) -> Element {
    return provide({ locale_local().provides(StableValue { rstd::move(locale) }) }, rstd::move(content));
}
}

template struct vui::compose::compiler::NamedCall<&vui::compose::current_locale>;
