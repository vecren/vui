module vui;
import :l10n.integer;

using namespace rstd::prelude;

namespace vui::l10n {
namespace {
auto integer_format(ref<str> locale) -> const integer_detail::IntegerFormat & {
    if (auto *format = integer_detail::find_format(locale))
        return *format;
    return integer_detail::formats[0];
}
}

auto cardinal_plural(ref<str> locale, i64 value) -> PluralCategory {
    using Category = PluralCategory;
    using integer_detail::IntegerPluralRule;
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
        if (digit == 1 && pair != 11)
            return Category::One;
        if (digit >= 2 && digit <= 4 && (pair < 12 || pair > 14))
            return Category::Few;
        return Category::Many;
    }
    case IntegerPluralRule::Polish: {
        const auto digit = count % 10, pair = count % 100;
        if (count == 1)
            return Category::One;
        if (digit >= 2 && digit <= 4 && (pair < 12 || pair > 14))
            return Category::Few;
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
