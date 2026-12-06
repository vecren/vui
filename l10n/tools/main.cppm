module;
#include <rstd/macro.hpp>

export module vui.arb;
import rstd;
import rstd.json;
import vui.l10n;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::path::PathBuf;

namespace {
namespace json = rstd::json;
namespace l10n = vui::l10n;

struct Bundle {
    ref<str> source;
    String locale;
    json::Value root;
};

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
    auto locale = l10n::canonical_locale(*requested);
    if (!locale)
        return Err(rstd::format("{}: {}", source, locale.unwrap_err()));
    if (locale->as_str() != *requested)
        return Err(rstd::format("{}: use canonical locale tag '{}'", source, *locale));
    return Ok(Bundle { source, locale.unwrap(), rstd::move(root) });
}

auto placeholders(const Bundle &base, ref<str> id, ref<str> message) -> Result<Vec<l10n::MessageParameter>, String> {
    auto fields = rstd_try(l10n::inspect_message(message));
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
        const auto typed = *kind == "int"_str ? l10n::ArgumentKind::Integer : l10n::ArgumentKind::Text;
        if (parameter.kind != l10n::ArgumentKind::Any && parameter.kind != typed)
            return Err(rstd::format("placeholder '{}' used with a different type", parameter.name));
        parameter.kind = typed;
    }
    return Ok(rstd::move(fields));
}

auto translated_pattern(const Bundle &bundle, ref<str> id, slice<l10n::MessageParameter> declared)
    -> Result<Option<ref<str>>, String> {
    auto value = bundle.root.get(id);
    if (!value)
        return Ok(None<ref<str>>());
    auto pattern = (*value)->as_str();
    if (!pattern)
        return Err("expected a message string"_Str);
    auto fields = rstd_try(l10n::inspect_message(*pattern));
    if (fields.len() != declared.len())
        return Err("translated placeholders do not match the source message"_Str);
    for (const auto &field : fields) {
        bool valid = false;
        for (const auto &parameter : declared)
            if (parameter.name == field.name && (field.kind == l10n::ArgumentKind::Any || parameter.kind == field.kind))
                valid = true;
        if (!valid)
            return Err(rstd::format("unexpected placeholder or incompatible type for '{}'", field.name));
    }
    return Ok(pattern);
}

auto cxx_literal(ref<str> value) -> String {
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
    result.push_str("\"_str"_str);
    return result;
}

auto report_error(const Bundle &bundle, ref<str> id, String reason) -> String {
    return rstd::format("{}: {}: {}", bundle.source, id, reason);
}

auto generate(ref<str> module, ref<str> name_space, slice<Bundle> bundles) -> Result<String, String> {
    const auto &base = bundles[usize {}];
    for (const auto &bundle : bundles) {
        for (auto [key, value] : (*bundle.root.as_object())->iter()) {
            const auto id = key->as_str();
            if (!id->starts_with("@"_str) && !base.root.get(id))
                return Err(report_error(bundle, id, "unknown message ID"_Str));
        }
    }

    auto output = rstd::format("export module {};\nimport vui;\nimport vui.compose;\nimport vui.l10n;\n"
                               "using namespace rstd::prelude;\nusing namespace rstd::literals;\n"
                               "namespace {} {{\n",
                               module,
                               name_space);
    output.push_str(
        "export inline auto supported_locales() -> slice<ref<str>> {\n  static constexpr ref<str> values[]{\n"_str);
    for (const auto &bundle : bundles)
        output.push_str(rstd::format("    {},\n", cxx_literal(bundle.locale.as_str())).as_str());
    output.push_str(
        "  };\n  return slice<ref<str>>::from_array(values);\n}\n"
        "namespace local_detail {\n"
        "inline auto selected_locale() -> usize {\n"
        "  auto locale = vui::compose::current_locale();\n"
        "  return locale ? vui::l10n::message_locale_index(supported_locales(), locale->message_locale.as_str()) : usize{};\n"
        "}\n}\n"_str);

    for (auto [key, value] : (*base.root.as_object())->iter()) {
        const auto id = key->as_str();
        if (id->starts_with("@"_str))
            continue;
        const auto message = value->as_str();
        if (!name_valid(id, true) || id == "supported_locales"_str || id == "local_detail"_str || !message)
            return Err(report_error(base, id, "expected a resource ID and a message string"_Str));
        auto result = placeholders(base, id, *message);
        if (!result)
            return Err(report_error(base, id, result.unwrap_err()));
        auto fields = result.unwrap();
        output.push_str(rstd::format("export inline auto {}(", id).as_str());
        for (usize i {}; i < fields.len(); ++i)
            output.push_str(rstd::format("{}{} value{}", i == usize() ? ""_str : ", "_str, fields[i].kind == l10n::ArgumentKind::Integer ? "i64"_str : "ref<str>"_str, i)
                                .as_str());
        output.push_str(") -> String {\n"_str);
        if (fields.is_empty()) {
            output.push_str("  static constexpr ref<str> messages[]{\n"_str);
        } else {
            output.push_str(
                "  struct Message { ref<str> locale, pattern; };\n  static constexpr Message messages[]{\n"_str);
        }
        for (const auto &bundle : bundles) {
            auto translated = translated_pattern(bundle, id, fields.as_slice());
            if (!translated)
                return Err(report_error(bundle, id, translated.unwrap_err()));
            const auto pattern = translated.unwrap();
            if (!pattern)
                rstd::io::eprintln("{}: {}: missing translation; using {}", bundle.source, id, base.locale);
            const auto tag = pattern ? bundle.locale.as_str() : base.locale.as_str();
            const auto source_message = pattern ? *pattern : *message;
            Vec<l10n::MessageArgument> sample;
            for (const auto &field : fields)
                sample.push({ field.name.as_str(),
                              field.kind == l10n::ArgumentKind::Integer ? Some(i64(2)) : None<i64>(),
                              "other"_str });
            auto checked = l10n::format_message(tag, source_message, sample.as_slice());
            if (!checked)
                return Err(report_error(bundle, id, checked.unwrap_err()));
            if (fields.is_empty())
                output.push_str(rstd::format("    {},\n", cxx_literal(checked->as_str())).as_str());
            else
                output.push_str(
                    rstd::format("    {{{}, {}}},\n", cxx_literal(tag), cxx_literal(source_message)).as_str());
        }
        output.push_str("  };\n"_str);
        if (fields.is_empty()) {
            output.push_str(
                "  return String::make(messages[local_detail::selected_locale().to_primitive()]);\n}\n"_str);
            continue;
        }
        output.push_str("  const vui::l10n::MessageArgument args[]{\n"_str);
        for (usize i {}; i < fields.len(); ++i) {
            auto name = cxx_literal(fields[i].name.as_str());
            if (fields[i].kind == l10n::ArgumentKind::Integer)
                output.push_str(rstd::format("    {{{}, Some(value{}), \"\"_str}},\n", name, i).as_str());
            else
                output.push_str(rstd::format("    {{{}, None(), value{}}},\n", name, i).as_str());
        }
        output.push_str(
            "  };\n"
            "  const auto index = local_detail::selected_locale().to_primitive();\n"
            "  const auto show = [&](const Message &message) {\n"
            "    return vui::l10n::format_message(message.locale, message.pattern, slice<vui::l10n::MessageArgument>::from_array(args),\n"
            "                                     vui::memory_allocator(vui::MemoryKind::Localization));\n"
            "  };\n"
            "  auto result = show(messages[index]);\n"
            "  if (!result && index != 0) result = show(messages[0]);\n"
            "  return rstd::move(result).unwrap_or(String{});\n}\n"_str);
    }
    output.push_str("}\n"_str);
    return Ok(rstd::move(output));
}

auto run(slice<String> args) -> Result<empty, String> {
    if (args.len() < usize(5))
        return Err("usage: vui-arb <module> <namespace> <output> <base.arb> [translation.arb...]"_Str);
    const auto module = args[usize(1)].as_str(), space = args[usize(2)].as_str();
    if (!qualified_valid(module, true) || !qualified_valid(space, false))
        return Err("invalid C++ module or namespace name"_Str);
    Vec<Bundle> bundles;
    for (usize i(4); i < args.len(); ++i) {
        auto bundle = rstd_try(read_bundle(args[i].as_str()));
        for (const auto &existing : bundles)
            if (existing.locale == bundle.locale)
                return Err(rstd::format("{}: duplicate locale '{}'", bundle.source, bundle.locale));
        bundles.push(rstd::move(bundle));
    }
    auto output = rstd_try(generate(module, space, bundles.as_slice()));
    auto path = PathBuf::from(args[usize(3)].as_str());
    if (auto written = rstd::fs::write(path.as_path(), output.as_str()->as_bytes()); !written)
        return Err(rstd::format("{}: cannot write generated source: {:?}", args[usize(3)], written.unwrap_err()));
    return Ok(empty {});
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
