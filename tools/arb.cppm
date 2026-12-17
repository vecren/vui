module;
#include <rstd/macro.hpp>
#include <climits>
#include <string>
#include <unicode/locid.h>
#include <unicode/messagepattern.h>
#include <unicode/stringpiece.h>

export module vui.arb;
import rstd;
import rstd.json;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::path::PathBuf;

namespace {
namespace json = rstd::json;

struct Bundle {
    ref<str> source;
    String locale;
    json::Value root;
};

enum class ArgumentKind { Any,
                          Integer,
                          Text };

struct MessageParameter {
    String name;
    ArgumentKind kind;
};

auto icu_bytes(ref<str> value) -> icu::StringPiece {
    return { reinterpret_cast<const char *>(value->as_bytes().as_raw_ptr()),
             static_cast<int32_t>(value->len().to_primitive()) };
}

auto utf8(const std::string &value) -> String {
    const auto raw =
        slice<u8>::from_raw_parts(ptr<u8>::from_raw_parts(reinterpret_cast<ptr<u8>::value_type *>(value.data())),
                                  usize(value.size()));
    return String::make(rstd::str_::from_utf8_unchecked(raw));
}

auto utf8(const icu::UnicodeString &value) -> String {
    std::string output;
    return utf8(value.toUTF8String(output));
}

auto canonical_locale(ref<str> tag) -> Result<String, String> {
    if (tag->is_empty() || tag->len() > usize(128))
        return Err(rstd::format("invalid locale '{}'", tag));
    UErrorCode status = U_ZERO_ERROR;
    auto locale = icu::Locale::forLanguageTag(icu_bytes(tag), status);
    locale.canonicalize(status);
    if (U_FAILURE(status) || locale.isBogus() || !*locale.getLanguage())
        return Err(rstd::format("invalid locale '{}'", tag));
    auto canonical = locale.toLanguageTag<std::string>(status);
    if (U_FAILURE(status))
        return Err(rstd::format("invalid locale: {}", u_errorName(status)));
    return Ok(utf8(canonical));
}

auto parse_message(ref<str> message) -> Result<icu::MessagePattern, String> {
    if (message->len() > usize(INT_MAX))
        return Err("message exceeds ICU size limit"_Str);
    UErrorCode status = U_ZERO_ERROR;
    UParseError error {};
    auto parsed = icu::MessagePattern(icu::UnicodeString::fromUTF8(icu_bytes(message)), &error, status);
    if (U_FAILURE(status))
        return Err(rstd::format("invalid message at {}: {}", error.offset, u_errorName(status)));
    return Ok(rstd::move(parsed));
}

auto inspect_message(const icu::MessagePattern &pattern) -> Result<Vec<MessageParameter>, String> {
    Vec<MessageParameter> fields;
    for (int32_t i = 0; i < pattern.countParts(); ++i) {
        const auto &part = pattern.getPart(i);
        if (part.getType() != UMSGPAT_PART_TYPE_ARG_START)
            continue;
        if (pattern.getPartType(i + 1) != UMSGPAT_PART_TYPE_ARG_NAME)
            return Err("message arguments must be named"_Str);
        auto name = utf8(pattern.getSubstring(pattern.getPart(i + 1)));
        auto kind = ArgumentKind::Any;
        if (part.getArgType() == UMSGPAT_ARG_TYPE_PLURAL)
            kind = ArgumentKind::Integer;
        else if (part.getArgType() != UMSGPAT_ARG_TYPE_NONE)
            return Err(rstd::format("unsupported format for argument '{}'; use a placeholder or integer plural",
                                    name.as_str()));

        bool seen = false;
        for (auto &field : fields) {
            if (field.name != name)
                continue;
            if (kind != ArgumentKind::Any)
                field.kind = kind;
            seen = true;
            break;
        }
        if (!seen)
            fields.push({ rstd::move(name), kind });
    }
    return Ok(rstd::move(fields));
}

auto text(const json::Value &object, ref<str> key) -> Option<ref<str>> {
    if (auto field = object.get(key))
        return (*field)->as_str();
    return None();
}

auto name_valid(ref<str> name, bool underscore) -> bool {
    if (name->is_empty())
        return false;
    bool first = true;
    for (auto item : name->as_bytes()) {
        const auto c = item.to_primitive();
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (!first && ((c >= '0' && c <= '9') || (underscore && c == '_')))))
            return false;
        first = false;
    }
    return true;
}

auto qualified_valid(ref<str> value, bool module) -> bool {
    bool expects_first = true, namespace_colon = false, partition = false;
    for (auto item : value->as_bytes()) {
        const auto c = item.to_primitive();
        if (namespace_colon) {
            if (c != ':')
                return false;
            namespace_colon = false;
        } else if (!expects_first && c == ':') {
            if (module && partition)
                return false;
            partition = module;
            namespace_colon = !module;
            expects_first = true;
        } else if (module && !expects_first && c == '.') {
            expects_first = true;
        } else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
                   (!expects_first && c >= '0' && c <= '9')) {
            expects_first = false;
        } else {
            return false;
        }
    }
    return !expects_first && !namespace_colon;
}

auto read_bundle(ref<str> source) -> Result<Bundle, String> {
    auto path = PathBuf::from(source);
    auto contents = rstd::fs::read_to_string(path.as_path());
    if (!contents)
        return Err(rstd::format("{}: cannot read ARB: {:?}", source, contents.unwrap_err()));
    auto parsed = json::from_str(contents->as_str(), { .reject_duplicate_keys = true });
    if (!parsed)
        return Err(rstd::format("{}: invalid ARB JSON: {:?}", source, parsed.unwrap_err()));
    auto root = parsed.unwrap();
    const auto requested = text(root, "@@locale"_str);
    if (!requested)
        return Err(rstd::format("{}: an ARB object with @@locale is required", source));
    auto locale = canonical_locale(*requested);
    if (!locale)
        return Err(rstd::format("{}: {}", source, locale.unwrap_err()));
    if (locale->as_str() != *requested)
        return Err(rstd::format("{}: use canonical locale tag '{}'", source, *locale));
    return Ok(Bundle { source, locale.unwrap(), rstd::move(root) });
}

auto placeholders(const Bundle &base, ref<str> id, const icu::MessagePattern &pattern)
    -> Result<Vec<MessageParameter>, String> {
    auto fields = rstd_try(inspect_message(pattern));
    const auto metadata = base.root.get(rstd::format("@{}", id));
    const auto declared = metadata ? (*metadata)->get("placeholders"_str) : None<ref<json::Value>>();
    if (declared && !(*declared)->is_object())
        return Err("placeholders must be an object"_Str);
    if (declared && (*declared)->as_object().unwrap()->len() != fields.len())
        return Err("placeholder declarations do not match the source message"_Str);
    for (auto &parameter : fields) {
        if (!name_valid(parameter.name.as_str(), true))
            return Err(rstd::format("invalid placeholder name '{}'", parameter.name));
        const auto descriptor = declared ? (*declared)->get(parameter.name) : None<ref<json::Value>>();
        const auto kind = descriptor ? text(**descriptor, "type"_str) : None<ref<str>>();
        if (!kind || (*kind != "int"_str && *kind != "String"_str))
            return Err(rstd::format("placeholder '{}' needs type int or String", parameter.name));
        const auto typed = *kind == "int"_str ? ArgumentKind::Integer : ArgumentKind::Text;
        if (parameter.kind != ArgumentKind::Any && parameter.kind != typed)
            return Err(rstd::format("placeholder '{}' used with a different type", parameter.name));
        parameter.kind = typed;
    }
    return Ok(rstd::move(fields));
}

auto translated_pattern(const Bundle &bundle, ref<str> id, slice<MessageParameter> declared)
    -> Result<Option<icu::MessagePattern>, String> {
    auto value = bundle.root.get(id);
    if (!value)
        return Ok(None<icu::MessagePattern>());
    auto pattern = (*value)->as_str();
    if (!pattern)
        return Err("expected a message string"_Str);
    auto parsed = rstd_try(parse_message(*pattern));
    auto fields = rstd_try(inspect_message(parsed));
    if (fields.len() != declared.len())
        return Err("translated placeholders do not match the source message"_Str);
    for (const auto &field : fields) {
        bool valid = false;
        for (const auto &parameter : declared)
            if (parameter.name == field.name && (field.kind == ArgumentKind::Any || parameter.kind == field.kind))
                valid = true;
        if (!valid)
            return Err(rstd::format("unexpected placeholder or incompatible type for '{}'", field.name));
    }
    return Ok(Some(rstd::move(parsed)));
}

auto cxx_literal(ref<str> value, ref<str> suffix = "_str"_str) -> String {
    auto result = "\""_Str;
    for (auto item : value->as_bytes()) {
        const auto c = item.to_primitive();
        if (c == '\\' || c == '"') {
            result.push_ascii('\\');
            result.push_ascii(char(c));
        } else if (c >= 32 && c <= 126) {
            result.push_ascii(char(c));
        } else {
            result.push_ascii('\\');
            result.push_ascii(char('0' + ((c >> 6) & 7)));
            result.push_ascii(char('0' + ((c >> 3) & 7)));
            result.push_ascii(char('0' + (c & 7)));
        }
    }
    result.push_ascii('"');
    result.push_str(suffix);
    return result;
}

auto plural_category_name(ref<str> selector) -> Option<ref<str>> {
    if (selector == "zero"_str)
        return Some("Zero"_str);
    if (selector == "one"_str)
        return Some("One"_str);
    if (selector == "two"_str)
        return Some("Two"_str);
    if (selector == "few"_str)
        return Some("Few"_str);
    if (selector == "many"_str)
        return Some("Many"_str);
    if (selector == "other"_str)
        return Some("Other"_str);
    return None();
}

struct PluralVariant {
    Option<i64> exact;
    Option<ref<str>> category;
    int32_t start;
};

struct MessageCompiler {
    const icu::MessagePattern &pattern;
    slice<MessageParameter> fields;
    ref<str> locale;
    String output;

    void line(unsigned depth, ref<str> text) {
        while (depth > 0) {
            output.push_str("  "_str);
            --depth;
        }
        output.push_str(text);
        output.push_ascii('\n');
    }

    void literal(unsigned depth, const icu::UnicodeString &value) {
        if (value.isEmpty())
            return;
        auto text = utf8(value);
        if (fields.is_empty())
            output.push_str(text.as_str());
        else
            line(depth, rstd::format("output.push_str({});", cxx_literal(text.as_str())).as_str());
    }

    auto field_index(ref<str> name) const -> Option<usize> {
        for (usize i {}; i < fields.len(); ++i)
            if (fields[i].name.as_str() == name)
                return Some(usize(i));
        return None();
    }

    void append_integer(unsigned depth, usize index) {
        line(depth, rstd::format("vui::l10n::append_integer(output, {}, value{});", cxx_literal(locale), index).as_str());
    }

    auto emit_plural(int32_t arg, unsigned depth, usize index) -> Result<empty, String> {
        auto i = arg + 2;
        const auto limit = pattern.getLimitPartIndex(arg);
        if (pattern.getPartType(i) != UMSGPAT_PART_TYPE_ARG_SELECTOR) {
            if (pattern.getNumericValue(pattern.getPart(i)) != 0)
                return Err("nonzero plural offsets are not supported"_Str);
            ++i;
        }

        Vec<PluralVariant> variants;
        while (i < limit) {
            auto selector = utf8(pattern.getSubstring(pattern.getPart(i++)));
            Option<i64> exact;
            Option<ref<str>> category;
            const auto kind = pattern.getPartType(i);
            if (kind == UMSGPAT_PART_TYPE_ARG_INT || kind == UMSGPAT_PART_TYPE_ARG_DOUBLE) {
                auto number = utf8(pattern.getSubstring(pattern.getPart(i++)));
                exact = rstd::from_str<i64>(number.as_str()).ok();
                if (!exact)
                    return Err(rstd::format("expected an integer plural selector, found '{}'", selector.as_str()));
            } else {
                category = plural_category_name(selector.as_str());
                if (!category)
                    return Err(rstd::format("unsupported plural selector '{}'", selector.as_str()));
            }
            for (const auto &previous : variants)
                if (previous.exact == exact && previous.category == category)
                    return Err(rstd::format("duplicate plural selector '{}'", selector.as_str()));
            variants.push({ exact, category, i });
            i = pattern.getLimitPartIndex(i) + 1;
        }
        for (const auto &variant : variants) {
            if (!variant.exact)
                continue;
            const auto number = *variant.exact == i64::MIN ? "(-9223372036854775807LL - 1LL)"_Str
                                                           : rstd::format("{}", *variant.exact);
            line(depth, rstd::format("if (value{} == i64({})) {{", index, number.as_str()).as_str());
            rstd_try(emit(variant.start, depth + 1, Some(usize(index))));
            line(depth, "} else"_str);
        }
        if (variants.len() == usize(1) && variants[usize()].category == Some("Other"_str))
            return emit(variants[usize()].start, depth, Some(usize(index)));
        line(depth, rstd::format("switch (vui::l10n::cardinal_plural({}, value{})) {{", cxx_literal(locale), index).as_str());
        for (const auto &variant : variants) {
            if (!variant.category)
                continue;
            if (*variant.category == "Other"_str)
                line(depth, "default:"_str);
            else
                line(depth, rstd::format("case vui::l10n::PluralCategory::{}:", *variant.category).as_str());
            rstd_try(emit(variant.start, depth + 1, Some(usize(index))));
            line(depth + 1, "break;"_str);
        }
        line(depth, "}"_str);
        return Ok(empty {});
    }

    auto emit(int32_t start, unsigned depth, Option<usize> plural = {}) -> Result<empty, String> {
        const auto limit = pattern.getLimitPartIndex(start);
        auto cursor = pattern.getPart(start).getLimit();
        const auto &source = pattern.getPatternString();
        icu::UnicodeString pending;
        for (auto i = start + 1; i < limit; ++i) {
            const auto &part = pattern.getPart(i);
            if (part.getType() == UMSGPAT_PART_TYPE_INSERT_CHAR)
                continue;
            pending.append(source, cursor, part.getIndex() - cursor);
            cursor = part.getLimit();
            if (part.getType() == UMSGPAT_PART_TYPE_SKIP_SYNTAX)
                continue;
            literal(depth, pending);
            pending.remove();
            if (part.getType() == UMSGPAT_PART_TYPE_REPLACE_NUMBER) {
                if (!plural)
                    return Err("number replacement outside of plural message"_Str);
                append_integer(depth, *plural);
            } else if (part.getType() == UMSGPAT_PART_TYPE_ARG_START) {
                auto name = utf8(pattern.getSubstring(pattern.getPart(i + 1)));
                auto index = field_index(name.as_str());
                if (!index)
                    return Err(rstd::format("unknown placeholder '{}'", name.as_str()));
                if (part.getArgType() == UMSGPAT_ARG_TYPE_PLURAL)
                    rstd_try(emit_plural(i, depth, *index));
                else if (fields[*index].kind == ArgumentKind::Integer)
                    append_integer(depth, *index);
                else
                    line(depth, rstd::format("output.push_str(value{});", *index).as_str());
                i = pattern.getLimitPartIndex(i);
                cursor = pattern.getPart(i).getLimit();
            } else {
                return Err("unexpected message pattern part"_Str);
            }
        }
        pending.append(source, cursor, pattern.getPart(limit).getIndex() - cursor);
        literal(depth, pending);
        return Ok(empty {});
    }
};

auto compile_message(const icu::MessagePattern &pattern, slice<MessageParameter> fields, ref<str> locale)
    -> Result<String, String> {
    MessageCompiler compiler { pattern, fields, locale, {} };
    rstd_try(compiler.emit(0, 3));
    return Ok(rstd::move(compiler.output));
}

auto report_error(const Bundle &bundle, ref<str> id, String reason) -> String {
    return rstd::format("{}: {}: {}", bundle.source, id, reason);
}

auto js_specifier_valid(ref<str> specifier) -> bool {
    if (specifier->is_empty() || specifier->starts_with("."_str) || specifier->starts_with("/"_str))
        return false;
    for (auto byte : specifier->as_bytes()) {
        auto c = byte.to_primitive();
        if (c <= 32 || c == 127 || c == '"' || c == '\\' || c == '*')
            return false;
    }
    return true;
}

auto reserved_message_name(ref<str> name) -> bool {
    constexpr auto reserved =
        " alignas alignof and and_eq asm auto bitand bitor bool break case catch char char8_t char16_t char32_t "
        "class compl concept const consteval constexpr constinit const_cast continue co_await co_return co_yield "
        "decltype default delete do double dynamic_cast else enum explicit export extern false float for friend "
        "goto if inline int long mutable namespace new noexcept not not_eq nullptr operator or or_eq private protected "
        "public register reinterpret_cast requires return short signed sizeof static static_assert static_cast struct "
        "switch template this thread_local throw true try typedef typeid typename union unsigned using virtual void "
        "volatile wchar_t while xor xor_eq Messages messages supported_locales index_ String ref str i64 usize slice "_str;
    return reserved->contains(rstd::format(" {} ", name).as_str());
}

auto ts_parameter(ref<str> name) -> String {
    constexpr auto reserved =
        " arguments await break case catch class const continue debugger default delete do else enum eval export "
        "extends false finally for function if implements import in instanceof interface let new null package private "
        "protected public return static super switch this throw true try typeof var void while with yield "_str;
    return reserved->contains(rstd::format(" {} ", name).as_str()) ? rstd::format("_{}", name) : String::make(name);
}

struct JsBindings {
    ref<str> specifier;
    String functions, entries, declarations;

    explicit JsBindings(ref<str> name)
        : specifier(name),
          declarations(rstd::format("declare module \"{}\" {{\n  export interface Messages {{\n", name)) {}

    void add(ref<str> id, slice<MessageParameter> fields) {
        functions.push_str(rstd::format("inline auto {}(ref<str> locale", id).as_str());
        declarations.push_str(rstd::format("    readonly {}: ", id).as_str());
        String arguments;
        if (!fields.is_empty()) {
            declarations.push_ascii('(');
            for (usize i {}; i < fields.len(); ++i) {
                const auto &field = fields[i];
                const bool integer = field.kind == ArgumentKind::Integer;
                if (i != usize()) {
                    arguments.push_str(", "_str);
                    declarations.push_str(", "_str);
                }
                functions.push_str(rstd::format(", {} value{}", integer ? "i64"_str : "String"_str, i).as_str());
                arguments.push_str(rstd::format("value{}{}", i, integer ? ""_str : ".as_str()"_str).as_str());
                declarations.push_str(rstd::format("{}: {}", ts_parameter(field.name.as_str()), integer ? "number"_str : "string"_str).as_str());
            }
            declarations.push_str(") => "_str);
        }
        declarations.push_str("string\n"_str);
        functions.push_str(rstd::format(") -> String {{ return messages(locale).{}({}); }}\n", id, arguments).as_str());
        entries.push_str(rstd::format("    vui::js::Message::bind<js_bindings::{}>({}),\n", id, cxx_literal(id)).as_str());
    }

    void finish(String &output) {
        declarations.push_str("  }\n  export function useMessages(): Messages\n}\n"_str);
        if (!functions.is_empty()) {
            output.push_str("namespace js_bindings {\n"_str);
            output.push_str(functions.as_str());
            output.push_str("}\n"_str);
        }
        output.push_str("export inline auto vecjs_module() -> vui::js::NativeModule {\n"_str);
        if (!entries.is_empty()) {
            output.push_str("  static constexpr vui::js::Message entries[] {\n"_str);
            output.push_str(entries.as_str());
            output.push_str("  };\n"_str);
        }
        output.push_str(rstd::format("  return vui::js::message_module({}, supported_locales(), {});\n}}\n",
                                     cxx_literal(specifier),
                                     entries.is_empty() ? "{}"_str : "slice<vui::js::Message>::from_array(entries)"_str)
                            .as_str());
    }
};

auto generate(ref<str> module, ref<str> name_space, slice<Bundle> bundles, JsBindings *js) -> Result<String, String> {
    const auto &base = bundles[usize {}];
    for (const auto &bundle : bundles) {
        for (auto [key, value] : (*bundle.root.as_object())->iter()) {
            const auto id = key->as_str();
            if (!id->starts_with("@"_str) && !base.root.get(id))
                return Err(report_error(bundle, id, "unknown message ID"_Str));
        }
    }

    auto output = rstd::format("export module {};\nimport vui;\nimport vui.compose;\n{}"
                               "using namespace rstd::prelude;\nusing namespace rstd::literals;\n"
                               "namespace {} {{\n",
                               module,
                               js ? "import vui.js;\n"_str : ""_str,
                               name_space);
    output.push_str(
        "export inline auto supported_locales() -> slice<ref<str>> {\n  static constexpr ref<str> values[]{\n"_str);
    for (const auto &bundle : bundles)
        output.push_str(rstd::format("    {},\n", cxx_literal(bundle.locale.as_str())).as_str());
    output.push_str(
        "  };\n  return slice<ref<str>>::from_array(values);\n}\n"
        "export class Messages {\n"
        "  usize index_;\n"
        "public:\n"
        "  explicit Messages(ref<str> locale) : index_(vui::l10n::message_locale_index(supported_locales(), locale)) {}\n"_str);
    String accessors;

    Vec<Option<ref<str>>> integer_messages;
    integer_messages.resize(bundles.len(), {});
    for (auto [key, value] : (*base.root.as_object())->iter()) {
        const auto id = key->as_str();
        if (id->starts_with("@"_str))
            continue;
        const auto message = value->as_str();
        if (!name_valid(id, true) || !message)
            return Err(report_error(base, id, "expected a resource ID and a message string"_Str));
        if (reserved_message_name(id))
            return Err(report_error(base, id, "reserved C++ message ID"_Str));
        if (js && (id == "js_bindings"_str || id == "vecjs_module"_str))
            return Err(report_error(base, id, "message ID conflicts with JS bindings"_Str));
        auto parsed = parse_message(*message);
        if (!parsed)
            return Err(report_error(base, id, parsed.unwrap_err()));
        auto result = placeholders(base, id, *parsed);
        if (!result)
            return Err(report_error(base, id, result.unwrap_err()));
        auto fields = result.unwrap();
        if (js)
            js->add(id, fields.as_slice());
        auto base_code = compile_message(*parsed, fields.as_slice(), base.locale.as_str());
        if (!base_code)
            return Err(report_error(base, id, base_code.unwrap_err()));

        auto signature = rstd::format("auto {}(", id);
        String arguments;
        bool has_integer = false;
        for (usize i {}; i < fields.len(); ++i) {
            const bool integer = fields[i].kind == ArgumentKind::Integer;
            has_integer |= integer;
            const auto separator = i == usize() ? ""_str : ", "_str;
            signature.push_str(rstd::format("{}{} value{}", separator, integer ? "i64"_str : "ref<str>"_str, i).as_str());
            arguments.push_str(rstd::format("{}value{}", separator, i).as_str());
        }
        output.push_str(signature.as_str());
        output.push_str(") const -> String {\n"_str);
        accessors.push_str(rstd::format("export [[vui::compose]] inline {}) -> String {{\n"
                                        "  return messages().{}({});\n}}\n",
                                        signature.as_str(),
                                        id,
                                        arguments.as_str())
                               .as_str());
        const auto literal = fields.is_empty();
        if (literal)
            output.push_str("  static constexpr ref<str> messages[]{\n"_str);
        else
            output.push_str("  String output;\n  switch (index_.to_primitive()) {\n"_str);
        const auto emit = [&](usize index, ref<str> code) {
            if (has_integer && !integer_messages[index])
                integer_messages[index] = Some(ref<str>(id));
            if (literal) {
                output.push_str(rstd::format("    {},\n", cxx_literal(code)).as_str());
            } else {
                if (index == usize())
                    output.push_str("    default:\n"_str);
                else
                    output.push_str(rstd::format("    case {}:\n", index).as_str());
                output.push_str(code);
                output.push_str("      break;\n"_str);
            }
        };
        emit(usize(), base_code->as_str());
        for (usize i { 1 }; i < bundles.len(); ++i) {
            const auto &bundle = bundles[i];
            auto translated = translated_pattern(bundle, id, fields.as_slice());
            if (!translated)
                return Err(report_error(bundle, id, translated.unwrap_err()));
            if (!*translated) {
                rstd::io::eprintln("{}: {}: missing translation; using {}", bundle.source, id, base.locale);
                if (literal)
                    emit(i, base_code->as_str());
                continue;
            }
            auto code = compile_message(**translated, fields.as_slice(), bundle.locale.as_str());
            if (!code)
                return Err(report_error(bundle, id, code.unwrap_err()));
            emit(i, code->as_str());
        }
        if (literal)
            output.push_str("  };\n  return String::make(messages[index_.to_primitive()]);\n}\n"_str);
        else
            output.push_str("  }\n  return output;\n}\n"_str);
    }
    output.push_str("};\nexport inline auto messages(ref<str> locale) -> Messages { return Messages(locale); }\n"
                    "export [[vui::compose]] inline auto messages() -> Messages {\n"
                    "  auto locale = vui::compose::current_locale();\n"
                    "  return messages(locale.message_locale.as_str());\n}\n"_str);
    output.push_str(accessors.as_str());
    if (js)
        js->finish(output);
    for (usize i {}; i < bundles.len(); ++i) {
        if (auto id = integer_messages[i]) {
            const auto &bundle = bundles[i];
            auto detail = rstd::format("no integer format for locale '{}'", bundle.locale.as_str());
            auto message = report_error(bundle, *id, rstd::move(detail));
            output.push_str(rstd::format("static_assert(vui::l10n::has_integer_format({}), {});\n",
                                         cxx_literal(bundle.locale.as_str()).as_str(),
                                         cxx_literal(message.as_str(), ""_str).as_str())
                                .as_str());
        }
    }
    output.push_str("}\n"_str);
    return Ok(rstd::move(output));
}

auto file_identity(ref<str> name) -> PathBuf {
    using rstd::path::Path;
    const auto path = ref<Path>(name);
    if (auto resolved = rstd::fs::canonicalize(path))
        return resolved.unwrap();
    if (auto file = path.file_name()) {
        const auto parent = path.parent().unwrap_or(ref<Path>("."_str));
        if (auto dir = rstd::fs::canonicalize(parent.is_empty() ? ref<Path>("."_str) : parent))
            return dir->join(ref<Path>(*file));
    }
    return PathBuf::from(name);
}

auto write_output(ref<str> name, ref<str> contents) -> Result<empty, String> {
    auto path = PathBuf::from(name);
    if (auto written = rstd::fs::write(path.as_path(), contents->as_bytes()); !written)
        return Err(rstd::format("{}: cannot write generated source: {:?}", name, written.unwrap_err()));
    return Ok(empty {});
}

auto run(slice<String> args) -> Result<empty, String> {
    const bool javascript = args.len() > usize(4) && args[usize(4)].as_str() == "--js"_str;
    const usize first(javascript ? 7 : 4);
    if (args.len() <= first)
        return Err("usage: vui-arb <module> <namespace> <output> [--js <specifier> <output.d.ts>] <base.arb> [translation.arb...]"_Str);
    const auto module = args[usize(1)].as_str(), space = args[usize(2)].as_str();
    if (!qualified_valid(module, true) || !qualified_valid(space, false))
        return Err("invalid C++ module or namespace name"_Str);
    const auto cpp = args[usize(3)].as_str();
    if (cpp->is_empty())
        return Err("expected a C++ output path"_Str);
    const auto source_path = file_identity(cpp);
    Option<JsBindings> js;
    Option<PathBuf> types_path;
    if (javascript) {
        const auto specifier = args[usize(5)].as_str(), types = args[usize(6)].as_str();
        if (!js_specifier_valid(specifier))
            return Err("invalid JS module specifier"_Str);
        types_path = Some(file_identity(types));
        if (types->is_empty() || types_path->as_path() == source_path.as_path())
            return Err("expected distinct C++ and TypeScript outputs"_Str);
        js = Some(JsBindings(specifier));
    }
    Vec<Bundle> bundles;
    for (usize i(first); i < args.len(); ++i) {
        const auto input = file_identity(args[i].as_str());
        if (input.as_path() == source_path.as_path() || (types_path && input.as_path() == types_path->as_path()))
            return Err("cannot overwrite an ARB input"_Str);
        auto bundle = rstd_try(read_bundle(args[i].as_str()));
        for (const auto &existing : bundles)
            if (existing.locale == bundle.locale)
                return Err(rstd::format("{}: duplicate locale '{}'", bundle.source, bundle.locale));
        bundles.push(rstd::move(bundle));
    }
    auto output = rstd_try(generate(module, space, bundles.as_slice(), js ? &*js : nullptr));
    if (js)
        rstd_try(write_output(args[usize(6)].as_str(), js->declarations.as_str()));
    return write_output(cpp, output.as_str());
}
}

extern "C++" int main(int argc, char **argv) {
    rstd::env::args_init(argc, argv);
    const auto args = rstd::iter::from_iter<Vec<String>>(rstd::env::args());
    if (auto result = run(args.as_slice()); !result) {
        rstd::io::eprintln("vui-arb: {}", result.unwrap_err());
        return 1;
    }
    return 0;
}
