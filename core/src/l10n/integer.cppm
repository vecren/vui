export module vui:l10n.integer;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::l10n::integer_detail {
enum class IntegerPluralRule { Other,
                               One,
                               Spanish,
                               French,
                               EastSlavic,
                               Polish };

struct IntegerFormat {
    ref<str> locale;
    ref<str> separator;
    IntegerPluralRule plural;
};

// CLDR integer cardinal rules and grouping separators for the current ARB locales.
constexpr IntegerFormat formats[] {
    { "en"_str, ","_str, IntegerPluralRule::One },
    { "de"_str, "."_str, IntegerPluralRule::One },
    { "es"_str, "."_str, IntegerPluralRule::Spanish },
    { "fr"_str, "\u202f"_str, IntegerPluralRule::French },
    { "it"_str, "."_str, IntegerPluralRule::Spanish },
    { "pl"_str, "\u00a0"_str, IntegerPluralRule::Polish },
    { "pt-BR"_str, "."_str, IntegerPluralRule::French },
    { "ru"_str, "\u00a0"_str, IntegerPluralRule::EastSlavic },
    { "uk"_str, "\u00a0"_str, IntegerPluralRule::EastSlavic },
    { "zh-Hans"_str, ","_str, IntegerPluralRule::Other },
};

constexpr auto find_format(ref<str> locale) -> const IntegerFormat * {
    for (const auto &format : formats)
        if (format.locale == locale)
            return &format;
    return nullptr;
}
}

export namespace vui::l10n {
enum class PluralCategory { Zero,
                            One,
                            Two,
                            Few,
                            Many,
                            Other };

constexpr auto has_integer_format(ref<str> locale) -> bool {
    return integer_detail::find_format(locale) != nullptr;
}
auto cardinal_plural(ref<str> locale, i64 value) -> PluralCategory;
void append_integer(String &output, ref<str> locale, i64 value);
}
