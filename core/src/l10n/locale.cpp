module vui;
import :l10n.locale;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::l10n {
namespace {
constexpr auto lower(char c) -> char { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; }
constexpr auto upper(char c) -> char { return c >= 'a' && c <= 'z' ? c - ('a' - 'A') : c; }
constexpr auto is_alpha(char c) -> bool { return lower(c) >= 'a' && lower(c) <= 'z'; }
constexpr auto is_digit(char c) -> bool { return c >= '0' && c <= '9'; }
constexpr auto is_alnum(char c) -> bool { return is_alpha(c) || is_digit(c); }

auto all_ascii(ref<str> text, auto accepts) -> bool {
    for (auto byte : text.as_bytes())
        if (!accepts(char(byte.to_primitive())))
            return false;
    return true;
}

auto equal(ref<str> left, ref<str> right) -> bool {
    if (left.len() != right.len())
        return false;
    const auto a = left.as_bytes();
    const auto b = right.as_bytes();
    for (usize i {}; i < a.len(); ++i)
        if (lower(char(a[i].to_primitive())) != lower(char(b[i].to_primitive())))
            return false;
    return true;
}

auto take(ref<str> &rest) -> ref<str> {
    if (auto parts = rest.split_once("-"_str)) {
        rest = parts->get<1>();
        return parts->get<0>();
    }
    const auto part = rest;
    rest = ""_str;
    return part;
}

auto head(ref<str> rest) -> ref<str> { return take(rest); }

struct LocaleTag {
    ref<str> language, script, region, suffix;
};

struct Alias {
    ref<str> from, to;
};

// CLDR aliases for shipped languages and the common legacy RTL spellings.
constexpr Alias language_aliases[] {
    { "cmn"_str, "zh"_str },
    { "zho"_str, "zh"_str },
    { "chi"_str, "zh"_str },
    { "eng"_str, "en"_str },
    { "deu"_str, "de"_str },
    { "ger"_str, "de"_str },
    { "spa"_str, "es"_str },
    { "fra"_str, "fr"_str },
    { "fre"_str, "fr"_str },
    { "rus"_str, "ru"_str },
    { "ukr"_str, "uk"_str },
    { "iw"_str, "he"_str },
    { "ji"_str, "yi"_str },
};
constexpr Alias region_aliases[] {
    { "DD"_str, "DE"_str },
    { "FX"_str, "FR"_str },
    { "UK"_str, "GB"_str },
};

auto with_alias(ref<str> original, slice<Alias> aliases) -> ref<str> {
    for (const auto &alias : aliases)
        if (equal(original, alias.from))
            return alias.to;
    return original;
}

auto valid_suffix(ref<str> suffix) -> bool {
    auto part = head(suffix);
    while (part.len() >= usize(4)) {
        if (part.len() > usize(8) || !all_ascii(part, is_alnum) ||
            (part.len() == usize(4) && !is_digit(char(part.as_bytes()[usize(0)].to_primitive()))))
            return false;
        (void)take(suffix);
        part = head(suffix);
    }

    unsigned long long extensions {};
    while (!suffix.is_empty()) {
        const auto singleton = take(suffix);
        if (singleton.len() != usize(1) || !all_ascii(singleton, is_alnum) || suffix.is_empty())
            return false;
        const auto key = lower(char(singleton.as_bytes()[usize(0)].to_primitive()));
        const auto mask = 1ULL << unsigned(is_digit(key) ? key - '0' : 10 + key - 'a');
        if ((extensions & mask) != 0)
            return false;
        extensions |= mask;

        if (key == 'x') {
            while (!suffix.is_empty()) {
                const auto value = take(suffix);
                if (value.is_empty() || value.len() > usize(8) || !all_ascii(value, is_alnum))
                    return false;
            }
            return true;
        }

        part = head(suffix);
        if (part.len() < usize(2))
            return false;
        while (part.len() >= usize(2)) {
            if (part.len() > usize(8) || !all_ascii(part, is_alnum))
                return false;
            (void)take(suffix);
            part = head(suffix);
        }
    }
    return true;
}

auto parse(ref<str> input) -> Option<LocaleTag> {
    if (input.is_empty() || input.len() > usize(128) || input.ends_with("-"_str))
        return None();
    auto rest = input;
    const auto language = take(rest);
    if (language.len() < usize(2) || language.len() > usize(8) ||
        !all_ascii(language, is_alpha) || equal(language, "und"_str))
        return None();

    LocaleTag tag { with_alias(language, slice<Alias>::from_array(language_aliases)),
                    ""_str,
                    ""_str,
                    ""_str };
    if (equal(tag.language, "zh"_str) && equal(head(rest), "cmn"_str))
        (void)take(rest);
    auto part = head(rest);
    if (part.len() == usize(4) && all_ascii(part, is_alpha)) {
        tag.script = take(rest);
        part = head(rest);
    }
    if ((part.len() == usize(2) && all_ascii(part, is_alpha)) ||
        (part.len() == usize(3) && all_ascii(part, is_digit)))
        tag.region = with_alias(take(rest), slice<Alias>::from_array(region_aliases));
    if (!valid_suffix(rest))
        return None();
    tag.suffix = rest;
    return Some(tag);
}

struct Likely {
    ref<str> language, script, region;
};

// CLDR likelySubtags for shipped languages and common RTL locale defaults.
// For unlisted languages, do not guess a script or region.
constexpr Likely likely_subtags[] {
    { "en"_str, "Latn"_str, "US"_str },
    { "de"_str, "Latn"_str, "DE"_str },
    { "es"_str, "Latn"_str, "ES"_str },
    { "fr"_str, "Latn"_str, "FR"_str },
    { "ru"_str, "Cyrl"_str, "RU"_str },
    { "uk"_str, "Cyrl"_str, "UA"_str },
    { "zh"_str, "Hans"_str, "CN"_str },
    { "ar"_str, "Arab"_str, "EG"_str },
    { "fa"_str, "Arab"_str, "IR"_str },
    { "he"_str, "Hebr"_str, "IL"_str },
    { "ur"_str, "Arab"_str, "PK"_str },
    { "ps"_str, "Arab"_str, "AF"_str },
    { "yi"_str, "Hebr"_str, "UA"_str },
    { "dv"_str, "Thaa"_str, "MV"_str },
    { "ckb"_str, "Arab"_str, "IQ"_str },
    { "sd"_str, "Arab"_str, "PK"_str },
    { "ug"_str, "Arab"_str, "CN"_str },
};

auto traditional_chinese_region(ref<str> region) -> bool {
    constexpr ref<str> regions[] {
        "AU"_str,
        "BN"_str,
        "GB"_str,
        "GF"_str,
        "HK"_str,
        "ID"_str,
        "MO"_str,
        "PA"_str,
        "PF"_str,
        "PH"_str,
        "SR"_str,
        "TH"_str,
        "TW"_str,
        "US"_str,
        "VN"_str,
    };
    for (auto value : regions)
        if (equal(region, value))
            return true;
    return false;
}

auto maximize(LocaleTag tag) -> LocaleTag {
    if (equal(tag.script, "Zzzz"_str))
        tag.script = ""_str;
    if (equal(tag.region, "ZZ"_str))
        tag.region = ""_str;
    if (equal(tag.language, "zh"_str)) {
        if (tag.script.is_empty() && traditional_chinese_region(tag.region))
            tag.script = "Hant"_str;
        if (tag.region.is_empty() && equal(tag.script, "Hant"_str))
            tag.region = "TW"_str;
    } else if (tag.script.is_empty()) {
        if (equal(tag.language, "sd"_str) && equal(tag.region, "IN"_str))
            tag.script = "Deva"_str;
        if (equal(tag.language, "ug"_str) && (equal(tag.region, "KZ"_str) || equal(tag.region, "MN"_str)))
            tag.script = "Cyrl"_str;
    }
    for (const auto &likely : likely_subtags) {
        if (!equal(tag.language, likely.language))
            continue;
        if (tag.script.is_empty())
            tag.script = likely.script;
        if (tag.region.is_empty())
            tag.region = likely.region;
        break;
    }
    return tag;
}

auto right_to_left(ref<str> script) -> bool {
    constexpr ref<str> rtl[] {
        "Adlm"_str,
        "Arab"_str,
        "Hebr"_str,
        "Mand"_str,
        "Mend"_str,
        "Nkoo"_str,
        "Rohg"_str,
        "Samr"_str,
        "Syrc"_str,
        "Thaa"_str,
        "Yezi"_str,
    };
    for (auto value : rtl)
        if (equal(script, value))
            return true;
    return false;
}

auto match(slice<ref<str>> supported, ref<str> preference) -> Option<usize> {
    const auto desired = parse(preference);
    if (!desired)
        return None();
    const auto effective = maximize(*desired);
    Option<usize> best;
    unsigned rank {};
    for (usize i {}; i < supported.len(); ++i) {
        const auto candidate = parse(supported[i]);
        if (!candidate || !equal(desired->language, candidate->language))
            continue;
        if (equal(desired->script, candidate->script) && equal(desired->region, candidate->region) &&
            equal(desired->suffix, candidate->suffix))
            return Some(i);
        const auto resolved = maximize(*candidate);
        if (!equal(effective.script, resolved.script))
            continue;
        const unsigned next = equal(effective.region, resolved.region) ? 3
                              : candidate->region.is_empty()           ? 2
                                                                       : 1;
        if (next > rank) {
            rank = next;
            best = Some(i);
        }
    }
    return best;
}

void append_subtag(String &output, ref<str> text, auto casing) {
    if (text.is_empty())
        return;
    if (!output.as_str().is_empty())
        output.push_ascii('-');
    bool first = true;
    for (auto byte : text.as_bytes()) {
        output.push_ascii(casing(char(byte.to_primitive()), first));
        first = false;
    }
}
}

auto canonical_locale(ref<str> input) -> Result<String, String> {
    const auto tag = parse(input);
    if (!tag)
        return Err(rstd::format("invalid locale '{}'", input));
    constexpr auto lowercase = [](char c, bool) {
        return lower(c);
    };
    String result;
    append_subtag(result, tag->language, lowercase);
    append_subtag(result, tag->script, [](char c, bool first) {
        return first ? upper(c) : lower(c);
    });
    append_subtag(result, tag->region, [](char c, bool) {
        return upper(c);
    });
    append_subtag(result, tag->suffix, lowercase);
    return Ok(rstd::move(result));
}

auto resolve_locale(slice<ref<str>> supported, slice<String> preferred) -> LocaleSelection {
    if (supported.is_empty())
        return {};
    usize index {};
    for (const auto &preference : preferred)
        if (auto found = match(supported, preference.as_str())) {
            index = *found;
            break;
        }
    const auto locale = parse(supported[index]);
    return { index, locale && right_to_left(maximize(*locale).script) };
}

auto message_locale_index(slice<ref<str>> supported, ref<str> requested) -> usize {
    for (usize i {}; i < supported.len(); ++i)
        if (supported[i] == requested)
            return i;
    return match(supported, requested).unwrap_or(usize {});
}
} // namespace vui::l10n
