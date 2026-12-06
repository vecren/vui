module vui.l10n;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::l10n {
namespace {
enum class IntegerPluralRule { Other, One, Spanish, French, EastSlavic };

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
    { "ru"_str, "\u00a0"_str, IntegerPluralRule::EastSlavic },
    { "uk"_str, "\u00a0"_str, IntegerPluralRule::EastSlavic },
    { "zh-Hans"_str, ","_str, IntegerPluralRule::Other },
};

auto find_format(ref<str> locale) -> const IntegerFormat* {
    for (const auto &format : formats)
        if (format.locale == locale)
            return &format;
    return nullptr;
}

auto integer_format(ref<str> locale) -> const IntegerFormat& {
    if (auto *format = find_format(locale))
        return *format;
    return formats[0];
}
}

auto has_integer_format(ref<str> locale) -> bool {
    return find_format(locale) != nullptr;
}

auto cardinal_plural(ref<str> locale, i64 value) -> PluralCategory {
    using Category = PluralCategory;
    const auto count = value.unsigned_abs().to_primitive();
    const auto rule = integer_format(locale).plural;
    switch (rule) {
    case IntegerPluralRule::One:
        return count == 1 ? Category::One : Category::Other;
    case IntegerPluralRule::Spanish:
    case IntegerPluralRule::French:
        if (count == 1 || (count == 0 && rule == IntegerPluralRule::French))
            return Category::One;
        return count && count % 1'000'000 == 0 ? Category::Many : Category::Other;
    case IntegerPluralRule::EastSlavic: {
        const auto digit = count % 10, pair = count % 100;
        if (digit == 1 && pair != 11) return Category::One;
        if (digit >= 2 && digit <= 4 && (pair < 12 || pair > 14)) return Category::Few;
        return Category::Many;
    }
    case IntegerPluralRule::Other:
        return Category::Other;
    }
    rstd::unreachable();
}

void append_integer(String &output, ref<str> locale, i64 value) {
    const auto separator = integer_format(locale).separator;
    if (value < i64 {})
        output.push_ascii('-');
    auto remainder = value.unsigned_abs().to_primitive();
    char digits[20];
    unsigned length {};
    do {
        digits[length++] = char('0' + remainder % 10);
        remainder /= 10;
    } while (remainder);
    while (length) {
        output.push_ascii(digits[--length]);
        if (length && length % 3 == 0)
            output.push_str(separator);
    }
}
} // namespace vui::l10n
