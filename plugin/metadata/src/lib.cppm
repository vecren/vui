export module vui.compose.metadata;
export import bindgento;
import std;

export namespace vui::metadata {
enum class Role { Value,
                  Action,
                  Content };

struct Field {
    std::string name;
    bindgento::Type type;
    bool initialized {};
    Role role { Role::Value };
    bool optional_callback {};
    std::vector<bindgento::Type> parameters;
    auto omittable() const -> bool { return initialized || optional_callback; }
    auto operator==(const Field &) const -> bool = default;
};

struct Component {
    std::string props;
    std::vector<Field> fields;
    auto operator==(const Component &) const -> bool = default;
};

using Key = std::pair<std::string, std::string>;
using Components = std::map<Key, Component>;
inline constexpr std::string_view compose = "vui.compose";
inline constexpr std::string_view format = "vui-components-v5";
inline constexpr std::size_t max_parameters = 1024;

auto write(const std::filesystem::path &file, const bindgento::Unit &unit, const Components &components) -> bool {
    std::ofstream out(file, std::ios::binary);
    out << format << '\n';
    if (!bindgento::write_unit(out, unit))
        return false;
    for (const auto &decl : unit.declarations) {
        if (decl.extension != compose)
            continue;
        auto it = components.find({ unit.module, decl.identity });
        if (it == components.end())
            return false;
        const auto &component = it->second;
        out << std::quoted(component.props) << ' ' << component.fields.size() << '\n';
        for (const auto &field : component.fields) {
            out << std::quoted(field.name) << ' ' << unsigned(field.role) << ' ';
            if (!bindgento::write_type(out, field.type) || field.parameters.size() > max_parameters)
                return false;
            out << field.initialized << ' ' << field.optional_callback << ' ' << field.parameters.size() << ' ';
            for (const auto &parameter : field.parameters)
                if (!bindgento::write_type(out, parameter))
                    return false;
            out << '\n';
        }
    }
    out.close();
    return out.good();
}

auto read(std::istream &in, Components &components) -> bindgento::Result<bindgento::Unit> {
    std::string version;
    if (!std::getline(in, version) || version != format)
        return std::unexpected("invalid or incompatible Vui metadata");
    auto unit = bindgento::read_record(in);
    if (!unit)
        return std::unexpected(unit.error());
    for (const auto &decl : unit->declarations) {
        if (decl.extension != compose)
            continue;
        Component component;
        std::size_t count;
        if (!(in >> std::quoted(component.props) >> count) || count > 65536)
            return std::unexpected("invalid Vui component: " + bindgento::location(decl));
        for (std::size_t i = 0; i < count; ++i) {
            auto &field = component.fields.emplace_back();
            unsigned role;
            std::size_t parameters;
            if (!(in >> std::quoted(field.name) >> role) || role > unsigned(Role::Content) ||
                !bindgento::read_type(in, field.type) || !(in >> field.initialized >> field.optional_callback >> parameters) ||
                parameters > max_parameters || (Role(role) == Role::Value && (field.optional_callback || parameters)))
                return std::unexpected("invalid Vui field: " + bindgento::location(decl));
            field.role = Role(role);
            for (std::size_t j = 0; j < parameters; ++j)
                if (!bindgento::read_type(in, field.parameters.emplace_back()))
                    return std::unexpected("invalid Vui parameter: " + bindgento::location(decl));
        }
        auto [it, inserted] = components.try_emplace(Key { unit->module, decl.identity }, std::move(component));
        if (!inserted && it->second != component)
            return std::unexpected("conflicting Vui component: " + bindgento::location(decl));
    }
    if (!(in >> std::ws).eof() || in.bad())
        return std::unexpected("trailing Vui metadata");
    return unit;
}
}
