module;
#include <climits>
#include <string>
#include <unicode/locid.h>
#include <unicode/messagepattern.h>
#include <unicode/msgfmt.h>
#include <unicode/stringpiece.h>
#include <unicode/uloc.h>

module vui.l10n;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::l10n {
namespace {
auto bytes(ref<str> value) -> icu::StringPiece {
    return { reinterpret_cast<const char *>(value->as_bytes().as_raw_ptr()),
             static_cast<int32_t>(value->len().to_primitive()) };
}

auto utf8(const std::string &value) -> String {
    auto raw = slice<u8>::from_raw_parts(ptr<u8>::from_raw_parts(reinterpret_cast<ptr<u8>::value_type *>(value.data())),
                                         usize(value.size()));
    // ICU produces valid UTF-8.
    return String::make(rstd::str_::from_utf8_unchecked(raw));
}

auto parse_locale(ref<str> tag) -> Option<icu::Locale> {
    if (tag->is_empty() || tag->len() > usize(128))
        return None();
    UErrorCode status = U_ZERO_ERROR;
    auto locale = icu::Locale::forLanguageTag(bytes(tag), status);
    locale.canonicalize(status);
    if (U_FAILURE(status) || locale.isBogus() || !*locale.getLanguage())
        return None();
    return Some(rstd::move(locale));
}

auto language_tag(const icu::Locale &locale) -> Result<String, String> {
    UErrorCode status = U_ZERO_ERROR;
    auto tag = locale.toLanguageTag<std::string>(status);
    if (U_FAILURE(status))
        return Err(rstd::format("invalid locale: {}", u_errorName(status)));
    return Ok(utf8(tag));
}

auto match(slice<ref<str>> supported, ref<str> preference) -> Option<usize> {
    auto desired = parse_locale(preference);
    if (!desired)
        return None();
    UErrorCode status = U_ZERO_ERROR;
    auto effective = *desired;
    effective.addLikelySubtags(status);
    if (U_FAILURE(status))
        return None();

    Option<usize> best;
    unsigned rank {};
    for (usize i {}; i < supported.len(); ++i) {
        auto candidate = parse_locale(supported[i]);
        if (!candidate)
            continue;
        if (*desired == *candidate)
            return Some(usize(i));
        auto resolved = *candidate;
        status = U_ZERO_ERROR;
        resolved.addLikelySubtags(status);
        if (U_FAILURE(status) || icu::StringPiece(effective.getLanguage()) != resolved.getLanguage() ||
            icu::StringPiece(effective.getScript()) != resolved.getScript())
            continue;
        const unsigned next = icu::StringPiece(effective.getCountry()) == resolved.getCountry() ? 3
                              : !*candidate->getCountry()                                       ? 2
                                                                                                : 1;
        if (next > rank) {
            rank = next;
            best = Some(usize(i));
        }
    }
    return best;
}

auto arg_kind(const icu::MessagePattern &pattern, int32_t index) -> Option<ArgumentKind> {
    switch (pattern.getPart(index).getArgType()) {
    case UMSGPAT_ARG_TYPE_NONE:
        return Some(ArgumentKind::Any);
    case UMSGPAT_ARG_TYPE_PLURAL:
    case UMSGPAT_ARG_TYPE_SELECTORDINAL:
        return Some(ArgumentKind::Integer);
    case UMSGPAT_ARG_TYPE_SELECT:
        return Some(ArgumentKind::Text);
    case UMSGPAT_ARG_TYPE_SIMPLE:
        if (pattern.getSubstring(pattern.getPart(index + 2)) == u"number")
            return Some(ArgumentKind::Integer);
        return None();
    case UMSGPAT_ARG_TYPE_CHOICE:
        return None();
    }
    return None();
}
}

auto canonical_locale(ref<str> tag) -> Result<String, String> {
    if (auto locale = parse_locale(tag))
        return language_tag(*locale);
    return Err(rstd::format("invalid locale '{}'", tag));
}

auto resolve_locale(slice<ref<str>> supported, slice<String> preferred) -> LocaleSelection {
    usize index {};
    for (const auto &preference : preferred)
        if (auto found = match(supported, preference.as_str())) {
            index = *found;
            break;
        }
    if (supported.is_empty())
        return {};
    const auto locale = parse_locale(supported[index]);
    return { index, locale && uloc_isRightToLeft(locale->getName()) };
}

auto message_locale_index(slice<ref<str>> supported, ref<str> requested) -> usize {
    for (usize i {}; i < supported.len(); ++i)
        if (supported[i] == requested)
            return i;
    return match(supported, requested).unwrap_or(usize {});
}

auto inspect_message(ref<str> pattern) -> Result<Vec<MessageParameter>, String> {
    if (pattern->len() > usize(INT_MAX))
        return Err("message exceeds ICU size limit"_Str);
    UErrorCode status = U_ZERO_ERROR;
    UParseError error {};
    const auto text = icu::UnicodeString::fromUTF8(bytes(pattern));
    const icu::MessagePattern parsed(text, &error, status);
    if (U_FAILURE(status))
        return Err(rstd::format("invalid message at {}: {}", error.offset, u_errorName(status)));

    Vec<MessageParameter> parameters;
    for (int32_t i = 0; i < parsed.countParts(); ++i) {
        if (parsed.getPartType(i) != UMSGPAT_PART_TYPE_ARG_START)
            continue;
        if (parsed.getPartType(i + 1) != UMSGPAT_PART_TYPE_ARG_NAME)
            return Err("message arguments must be named"_Str);
        std::string label;
        parsed.getSubstring(parsed.getPart(i + 1)).toUTF8String(label);
        auto name = utf8(label);
        const auto kind = arg_kind(parsed, i);
        if (!kind)
            return Err(rstd::format("unsupported format for argument '{}'", name));
        bool seen = false;
        for (auto &parameter : parameters) {
            if (parameter.name != name)
                continue;
            if (parameter.kind != ArgumentKind::Any && *kind != ArgumentKind::Any && parameter.kind != *kind)
                return Err(rstd::format("conflicting uses of argument '{}'", name));
            if (parameter.kind == ArgumentKind::Any)
                parameter.kind = *kind;
            seen = true;
            break;
        }
        if (!seen)
            parameters.push({ rstd::move(name), *kind });
    }
    return Ok(rstd::move(parameters));
}

auto format_message(ref<str> tag, ref<str> pattern, slice<MessageArgument> arguments,
                    const rstd::alloc::SharedAllocator &scratch) -> Result<String, String> {
    if (pattern->len() > usize(INT_MAX) || arguments.len() > usize(INT_MAX))
        return Err("message exceeds ICU size limit"_Str);
    auto locale = parse_locale(tag);
    if (!locale)
        return Err(rstd::format("invalid locale '{}'", tag));
    UErrorCode status = U_ZERO_ERROR;
    const icu::MessageFormat formatter(icu::UnicodeString::fromUTF8(bytes(pattern)), *locale, status);
    if (U_FAILURE(status))
        return Err(rstd::format("invalid message: {}", u_errorName(status)));

    auto names = Vec<icu::UnicodeString, rstd::alloc::SharedAllocator>::with_capacity_in(arguments.len(), scratch.clone());
    auto values = Vec<icu::Formattable, rstd::alloc::SharedAllocator>::with_capacity_in(arguments.len(), scratch.clone());
    for (const auto &arg : arguments) {
        if (arg.name->len() > usize(INT_MAX) || arg.text->len() > usize(INT_MAX))
            return Err("message argument exceeds ICU size limit"_Str);
        names.push(icu::UnicodeString::fromUTF8(bytes(arg.name)));
        values.push(arg.integer ? icu::Formattable(arg.integer->to_primitive())
                                : icu::Formattable(icu::UnicodeString::fromUTF8(bytes(arg.text))));
    }
    icu::UnicodeString rendered;
    formatter.format(names.as_ptr().as_raw_ptr(), values.as_ptr().as_raw_ptr(), static_cast<int32_t>(arguments.len().to_primitive()), rendered, status);
    if (U_FAILURE(status))
        return Err(rstd::format("message format failed: {}", u_errorName(status)));
    std::string output;
    rendered.toUTF8String(output);
    return Ok(utf8(output));
}
}
