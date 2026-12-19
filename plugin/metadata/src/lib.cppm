export module vui.compose.metadata;
export import bindgento;
import std;

// Same encoding as std::quoted with the default '"' delimiter and '\\' escape.
// libstdc++ 15.3 does not make the _Quoted_string stream operators reachable
// through `import std;`, so the metadata host tool fails to compile with Clang 22.
namespace vui::metadata::detail {
inline void put_quoted(std::ostream &o, const std::string &v) {
    o << '"';
    for (char c : v) {
        if (c == '"' || c == '\\')
            o << '\\';
        o << c;
    }
    o << '"';
}
inline auto get_quoted(std::istream &i, std::string &v) -> std::istream & {
    v.clear();
    char c;
    if (!(i >> c))
        return i;
    if (c != '"') {
        i.setstate(std::ios::failbit);
        return i;
    }
    while (i.get(c)) {
        if (c == '\\') {
            if (!i.get(c))
                break;
            v.push_back(c);
            continue;
        }
        if (c == '"')
            return i;
        v.push_back(c);
    }
    i.setstate(std::ios::failbit);
    return i;
}
}

export namespace vui::metadata {
enum class Role { Value,
                  Action,
                  Content };

struct Field {
    std::string name;
    bindgento::Type type;
    bool initialized {};
    Role role { Role::Value };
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
inline constexpr std::string_view format = "vui-components-v4";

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
        detail::put_quoted(out, component.props);
        out << ' ' << component.fields.size() << '\n';
        for (const auto &field : component.fields) {
            detail::put_quoted(out, field.name);
            out << ' ' << unsigned(field.role) << ' ';
            if (!bindgento::write_type(out, field.type))
                return false;
            out << field.initialized << '\n';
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
        if (!(detail::get_quoted(in, component.props) >> count) || count > 65536)
            return std::unexpected("invalid Vui component: " + bindgento::location(decl));
        for (std::size_t i = 0; i < count; ++i) {
            auto &field = component.fields.emplace_back();
            unsigned role;
            if (!(detail::get_quoted(in, field.name) >> role) || role > unsigned(Role::Content) ||
                !bindgento::read_type(in, field.type) || !(in >> field.initialized))
                return std::unexpected("invalid Vui field: " + bindgento::location(decl));
            field.role = Role(role);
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
