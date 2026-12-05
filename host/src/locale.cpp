module vui.host;
import :locale;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::host {
#if defined(__linux__) && !defined(__ANDROID__)
namespace {
constexpr auto is_lower(char c) -> bool { return c >= 'a' && c <= 'z'; }
constexpr auto is_digit(char c) -> bool { return c >= '0' && c <= '9'; }
constexpr auto lower(char c) -> char { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; }
constexpr auto upper(char c) -> char { return is_lower(c) ? c - ('a' - 'A') : c; }

auto all_ascii(ref<str> value, auto accepts) -> bool {
    for (auto byte : value.as_bytes())
        if (!accepts(byte.to_primitive()))
            return false;
    return true;
}

auto take_part(ref<str> &value, ref<str> separator) -> ref<str> {
    if (auto parts = value.split_once(separator)) {
        value = parts->get<1>();
        return parts->get<0>();
    }
    auto part = value;
    value = ""_str;
    return part;
}

auto locale_tag(ref<str> name) -> Option<String> {
    auto base = take_part(name, "@"_str);
    const auto modifier = name;
    base = take_part(base, "."_str);

    String normalized;
    for (auto byte : base.as_bytes()) {
        const auto c = lower(byte.to_primitive());
        if (!is_lower(c) && !is_digit(c) && c != '-' && c != '_')
            return None();
        normalized.push_ascii(c == '_' ? '-' : c);
    }
    auto rest = normalized.as_str();
    if (rest == "posix"_str || rest.ends_with("-"_str))
        return None();
    auto language = take_part(rest, "-"_str);
    if (language.len() < usize(2) || language.len() > usize(8) || !all_ascii(language, is_lower))
        return None();

    auto tag = String::make(language);
    auto part = take_part(rest, "-"_str);
    if (part.len() == usize(4) && all_ascii(part, is_lower)) {
        tag.push_ascii('-');
        bool first = true;
        for (auto byte : part.as_bytes()) {
            const auto c = byte.to_primitive();
            tag.push_ascii(first ? upper(c) : c);
            first = false;
        }
        part = take_part(rest, "-"_str);
    } else if (modifier == "latin"_str) {
        tag.push_str("-Latn"_str);
    } else if (modifier == "cyrillic"_str) {
        tag.push_str("-Cyrl"_str);
    }

    if ((part.len() == usize(2) && all_ascii(part, is_lower)) ||
        (part.len() == usize(3) && all_ascii(part, is_digit))) {
        tag.push_ascii('-');
        for (auto byte : part.as_bytes())
            tag.push_ascii(upper(byte.to_primitive()));
        part = take_part(rest, "-"_str);
    }
    while (!part.is_empty()) {
        auto bytes = part.as_bytes();
        if (part.len() > usize(8) ||
            (part.len() < usize(5) && !(part.len() == usize(4) && is_digit(bytes[usize(0)].to_primitive()))))
            return None();
        tag.push_ascii('-');
        tag.push_str(part);
        part = take_part(rest, "-"_str);
    }
    if (!rest.is_empty())
        return None();
    if (modifier == "valencia"_str && language == "ca"_str && !tag.as_str().ends_with("-valencia"_str))
        tag.push_str("-valencia"_str);
    return Some(rstd::move(tag));
}

void append_locale(Vec<String> &locales, ref<str> name) {
    if (auto tag = locale_tag(name)) {
        for (const auto &locale : locales)
            if (locale.as_str() == tag->as_str())
                return;
        locales.push(tag.unwrap());
    }
}
}
#endif

auto preferred_locales() -> Vec<String> {
    Vec<String> locales;
#if defined(__linux__) && !defined(__ANDROID__)
    if (auto languages = rstd::env::var("LANGUAGE"_str); languages.is_ok()) {
        auto rest = languages->as_str();
        while (!rest.is_empty())
            append_locale(locales, take_part(rest, ":"_str));
    }
    for (auto key : { "LC_ALL"_str, "LC_MESSAGES"_str, "LANG"_str }) {
        if (auto locale = rstd::env::var(key); locale.is_ok() && !locale->as_str().is_empty()) {
            append_locale(locales, locale->as_str());
            break;
        }
    }
#endif
    return locales;
}
}
