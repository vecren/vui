export module vui:l10n.locale;
import rstd;

using namespace rstd::prelude;

export namespace vui::l10n {
struct LocaleSelection {
    usize index;
    bool right_to_left {};
};

// The first supported tag is the default. Unrelated languages and scripts do not match.
auto resolve_locale(slice<ref<str>> supported, slice<String> preferred) -> LocaleSelection;
auto message_locale_index(slice<ref<str>> supported, ref<str> requested) -> usize;
auto canonical_locale(ref<str> tag) -> Result<String, String>;
}
