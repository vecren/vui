import std;
import bindgento;
import vui.compose.metadata;

namespace {
using namespace vui::metadata;
using bindgento::identifier;
using bindgento::qualified;
using Status = bindgento::Result<void>;

namespace js = bindgento::js;

struct Property {
    std::string field, name;
    bool initialized;
    Role role;
    js::ValueUse value;

    auto typescript(const js::TypeNames &names) const -> std::string {
        if (role == Role::Action)
            return "() => void";
        if (role == Role::Content)
            return "Content | (() => Content)";
        return names.ts(value.exposed);
    }
};

struct View {
    std::string alias, renderer, function, props;
    std::vector<Property> fields;

    void emit(std::ostream &cpp, std::ostream &ts, const js::TypeNames &names) const {
        if (alias != renderer) {
            ts << "  export { " << renderer << " as " << alias << " }\n";
            return;
        }
        cpp << "auto render_" << renderer
            << "(const NativeProps &input, vui::compose::CompositionContext &) -> vui::compose::Element {\n";
        ts << "  export function " << alias << "(props: {\n";
        std::ostringstream required, defaults;
        std::size_t index = 0;
        for (const auto &field : fields) {
            ts << "    " << field.name << (field.initialized ? "?: " : ": ") << field.typescript(names) << "\n";
            auto local = "value" + std::to_string(index++);
            cpp << "    auto " << local << " = input." << (field.initialized ? "optional" : "required")
                << "<decltype(::" << props << "::" << field.field << ")";
            if (field.role == Role::Value)
                cpp << ", " << field.value.policy;
            cpp << ">(\"" << field.name << "\"_str);\n";
            if (field.initialized)
                defaults << "    if (" << local << ") props." << field.field << " = " << local << ".unwrap();\n";
            else
                required << "        ." << field.field << " = rstd::move(" << local << "),\n";
        }
        cpp << "    ::" << props << " props {\n"
            << required.str() << "    };\n"
            << defaults.str();
        cpp << "    return ::" << function << "(rstd::move(props));\n}\n";
        ts << "  }): Element\n";
    }
};

struct Generator {
    using Properties = std::map<std::string, std::string>;
    std::map<std::tuple<Key, Properties, std::vector<std::string>>, std::string> renderers;
    std::set<std::string> imports;
    std::set<std::string> reserved;
    std::vector<View> views;

    auto component(js::Api &api, const js::Converters &converters, const bindgento::Selected &item,
                   const Component &props, std::string_view fields) -> Status {
        const auto &decl = item.declaration;
        const auto &alias = item.alias;
        if (!qualified(props.props, "::"))
            return std::unexpected("expected an Element component taking one aggregate props argument");
        Properties selected;
        std::set<std::string> public_names { "key" };
        while (!fields.empty()) {
            auto end = fields.find(',');
            auto entry = fields.substr(0, end);
            auto split = entry.find('=');
            std::string name(entry.substr(0, split));
            std::string property(split == entry.npos ? entry : entry.substr(split + 1));
            if (!identifier(name) || !identifier(property) || !public_names.insert(property).second ||
                !selected.emplace(name, property).second)
                return std::unexpected("invalid or duplicate property: " + std::string(entry));
            if (end == fields.npos)
                break;
            fields.remove_prefix(end + 1);
        }
        auto key = Key { std::string(item.module), decl.identity };
        auto [renderer, fresh] = renderers.try_emplace({ key, selected, converters.identity(alias) }, alias);
        auto &view = views.emplace_back(View { alias, renderer->second, decl.name, props.props, {} });
        if (!fresh)
            return {};
        std::vector<bindgento::Field> inputs;
        for (const auto &field : props.fields) {
            auto found = selected.find(field.name);
            if (found == selected.end()) {
                if (field.initialized)
                    continue;
                return std::unexpected("missing required property: " + field.name);
            }
            Property property { field.name, std::move(found->second), field.initialized, field.role, {} };
            selected.erase(found);
            if (field.role == Role::Value)
                inputs.push_back({ property.name, field.type });
            view.fields.push_back(std::move(property));
        }
        if (!selected.empty())
            return std::unexpected("unknown property: " + selected.begin()->first);
        auto uses = js::resolve_inputs(api, *item.owner, inputs, alias, converters);
        if (!uses)
            return std::unexpected(uses.error());
        auto use = uses->begin();
        for (auto &field : view.fields)
            if (field.role == Role::Value)
                field.value = std::move(*use++);
        return {};
    }

    auto write(std::span<char *> args, const js::Api &api) -> Status {
        std::string_view module(args[3]), space(args[4]);
        if (!bindgento::cpp_module(module) || !qualified(space, "::"))
            return std::unexpected("invalid module or namespace");
        imports.insert(api.imports.begin(), api.imports.end());
        std::ofstream cpp(args[1]), ts(args[2]);
        cpp << "export module " << module << ";\nimport vui.js;\n";
        for (const auto &source : imports)
            cpp << "import " << source << ";\n";
        cpp << "using namespace rstd::prelude;\nusing namespace rstd::literals;\nusing namespace vui::js;\n"
            << "namespace " << space << " {\n"
            << js::native_types(api, "::vui::js::");
        std::ostringstream types;
        if (!views.empty()) {
            reserved.insert({ "Content", "Element" });
            types << "  import type { Content, Element } from \"vui\"\n";
        }
        const js::TypeNames names(api, std::move(reserved));
        for (const auto &view : views)
            view.emit(cpp, types, names);
        cpp << "export auto vecjs_module() -> NativeModule {\n";
        if (!views.empty()) {
            cpp << "    static const NativeComponent components[] {\n";
            for (const auto &view : views)
                cpp << "        { \"" << view.alias << "\"_str, &render_" << view.renderer << " },\n";
            cpp << "    };\n";
        }
        cpp << js::vecjs_functions(api)
            << "    return { \"" << api.module << "\"_str, "
            << (views.empty() ? "{}" : "slice<NativeComponent>::from_array(components)") << ", "
            << (api.functions.empty() ? "{}" : "slice<NativeFunction>::from_array(functions)") << " };\n}\n}\n";
        ts << js::declarations(api, names, types.view());
        cpp.close();
        ts.close();
        if (!cpp || !ts)
            return std::unexpected("cannot write bindings or TypeScript declarations");
        return {};
    }
};

auto run(std::span<char *> args) -> Status {
    if (args.size() < 9)
        return std::unexpected("expected INPUT_DIR CPP_OUT TS_OUT CPP_MODULE NAMESPACE JS_MODULE and exports");
    std::vector<bindgento::Export> exports;
    std::vector<js::ConverterSpec> specs;
    std::vector<std::string> inputs;
    std::vector<std::optional<std::string_view>> fields;
    for (auto rest = args.subspan(6); !rest.empty();) {
        std::string_view option(rest.front());
        if (option == "--input") {
            if (rest.size() < 2 || !*rest[1])
                return std::unexpected("expected --input DIR");
            inputs.emplace_back(rest[1]);
            rest = rest.subspan(2);
            continue;
        }
        if (option == "--converter" && rest.size() >= 4) {
            specs.push_back({ rest[1], rest[2], rest[3] });
            rest = rest.subspan(4);
            continue;
        }
        bool component = option == "--component";
        unsigned count = component ? 4 : 3;
        if ((!component && option != "--function") || rest.size() < count)
            return std::unexpected("expected --component CXX NAME FIELDS, --function CXX NAME, --input DIR or --converter EXPORT DECODE ENCODE");
        exports.push_back({ rest[1], rest[2] });
        fields.push_back(component ? std::optional<std::string_view>(rest[3]) : std::nullopt);
        rest = rest.subspan(count);
    }
    if (exports.empty())
        return std::unexpected("expected at least one component or function");
    Components components;
    auto units = bindgento::load(args.front(), [&](std::istream &in, const std::filesystem::path &) {
        return vui::metadata::read(in, components);
    });
    if (!units)
        return std::unexpected(units.error());
    auto declarations = bindgento::Declarations::load(inputs, std::move(*units));
    if (!declarations)
        return std::unexpected(declarations.error());
    auto selected = declarations->select(exports);
    if (!selected)
        return std::unexpected(selected.error());
    auto converters = js::converters(*declarations, specs, exports);
    if (!converters)
        return std::unexpected(converters.error());

    Generator generator;
    std::vector<bindgento::Selected> functions;
    for (std::size_t i = 0; i < selected->size(); ++i) {
        const auto &item = (*selected)[i];
        generator.imports.emplace(item.module);
        if (fields[i])
            continue;
        if (item.declaration.extension == compose)
            return std::unexpected(location(item.declaration) + ": a Compose declaration requires --component");
        functions.push_back(item);
    }
    auto api = js::resolve(args[5], functions, {}, {}, *converters);
    if (!api)
        return std::unexpected(api.error());
    for (std::size_t i = 0; i < selected->size(); ++i) {
        if (!fields[i])
            continue;
        const auto &item = (*selected)[i];
        const auto &decl = item.declaration;
        if (!js::export_name(item.alias))
            return std::unexpected("invalid JS export: " + item.alias);
        auto it = components.find({ std::string(item.module), decl.identity });
        if (it == components.end())
            return std::unexpected(location(decl) + ": expected an Element component taking one aggregate props argument");
        generator.reserved.insert(item.alias);
        auto status = generator.component(*api, *converters, item, it->second, *fields[i]);
        if (!status)
            return std::unexpected(location(decl) + ": " + status.error());
    }
    return generator.write(args, *api);
}
}

int main(int argc, char **argv) {
    auto result = run(std::span(argv, static_cast<std::size_t>(argc)).subspan(1));
    if (!result) {
        std::println(std::cerr, "vui-js-bindgen: {}", result.error());
        return 1;
    }
    return 0;
}
