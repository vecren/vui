export module vui.l10n;
export import rstd;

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

enum class PluralCategory { Zero, One, Two, Few, Many, Other };

auto has_integer_format(ref<str> locale) -> bool;
auto cardinal_plural(ref<str> locale, i64 value) -> PluralCategory;
void append_integer(String &output, ref<str> locale, i64 value);
}
