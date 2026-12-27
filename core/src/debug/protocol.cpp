module vui.debug;
import :protocol;
import :types;
import vui;
import rstd;
import rstd.json;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::debug {
namespace {
using Json = rstd::json::Value;
using Array = rstd::json::Array;
using Name = ref<str>;
constexpr auto modern = "2026-07-28"_str;
constexpr auto legacy = "2025-11-25"_str;
constexpr auto max_reply_bytes = usize(2 * 1024 * 1024);
constexpr Name measure_reasons[] = { "initial"_str, "constraints"_str, "invalidated"_str, "padding"_str };
constexpr Name size_limits[] = { "none"_str, "minimum"_str, "maximum"_str, "preferred"_str, "intrinsic"_str, "padding"_str };
static_assert(sizeof(measure_reasons) / sizeof(Name) == unsigned(MeasureReason::Padding) + 1);
static_assert(sizeof(size_limits) / sizeof(Name) == unsigned(sizing::SizeLimit::Padding) + 1);
constexpr Name roles[] = {
    "generic"_str, "text"_str, "button"_str, "slider"_str, "textField"_str, "scrollArea"_str, "dialog"_str, "switch"_str, "image"_str, "radioButton"_str, "checkbox"_str, "progressBar"_str, "tab"_str, "tabList"_str, "link"_str, "comboBox"_str, "menu"_str, "menuItem"_str, "toolbar"_str
};
constexpr Name actions[] = {
    "activate"_str, "increment"_str, "decrement"_str, "scrollForward"_str, "scrollBackward"_str, "focus"_str, "scrollToPosition"_str, "longPress"_str
};
static_assert(sizeof(roles) / sizeof(Name) == unsigned(SemanticsRole::Toolbar) + 1);
static_assert(sizeof(actions) / sizeof(Name) == unsigned(SemanticsAction::LongPress) + 1);
struct Definition {
    Tool tool;
    Name name, description;
};
constexpr Definition tools[] = {
    { Tool::Snapshot, "ui_snapshot"_str, "Read public semantics. Filter by exact role, label, position or ancestor. Continue a page with only window and cursor."_str },
    { Tool::Wait, "ui_wait"_str, "Observe until all conditions match in one sample. No input, focus change or scrolling. Use count 0 for absence."_str },
    { Tool::Act, "ui_act"_str, "Use a fresh single-use ref to dispatch one semantic action. Await a later observation and optionally expect.all. Never retry an uncertain write."_str },
    { Tool::Inspect, "debug_inspect"_str, "Read layout and semantics together with the last completed frame identity. Diagnostic objects cannot be used for actions. Continue with window and cursor."_str }
};

auto object() -> Json { return Json::Object(rstd::json::Map::make()); }
auto text(Name value) -> Json { return Json::String(String::make(value)); }
auto integer(Serial value) -> Json { return Json::Number(rstd::json::Number::from_u64(u64(value))); }
auto number(Scalar value) -> Json {
    auto n = rstd::json::Number::from_f64(f64(value));
    return n ? Json::Number(n.unwrap()) : Json::Null();
}
auto token(Name prefix, Serial value) -> Json {
    return value ? Json::String(rstd::format("{}{}", prefix, value)) : Json::Null();
}

auto token_value(const Json &value, char prefix, Serial &out) -> bool {
    if (!value.is_string())
        return false;
    const auto bytes = value.as_str().unwrap()->as_bytes();
    if (bytes.len() < usize(2) || bytes.len() > usize(21) || bytes[usize()].to_primitive() != prefix ||
        bytes[usize(1)].to_primitive() == '0')
        return false;
    Serial n {};
    for (usize i(1); i < bytes.len(); ++i) {
        const unsigned d = bytes[i].to_primitive() - '0';
        if (d > 9 || n > (~Serial() - d) / 10)
            return false;
        n = 10 * n + d;
    }
    out = n;
    return true;
}

auto natural(const Json &value, unsigned &out, unsigned min = 0, unsigned max = 0xffffffffu) -> bool {
    const auto n = value.as_u64();
    if (!n || n->to_primitive() < min || n->to_primitive() > max)
        return false;
    out = unsigned(n->to_primitive());
    return true;
}
template <class T>
auto named(const Json &value, const auto &names, T &out) -> bool {
    unsigned i {};
    for (auto name : names) {
        if (value == name) {
            out = T(i);
            return true;
        }
        ++i;
    }
    return false;
}
auto only(const Json &obj, auto... keys) -> bool {
    return obj.is_object() && (*obj.as_object())->len() == usize((unsigned(bool(obj.get(keys))) + ...));
}
auto position(const Json &obj, Option<SemanticsPosition> &out) -> bool {
    SemanticsPosition pos {};
    if (!only(obj, "row"_str, "column"_str) || !natural(obj["row"_str], pos.row) || !natural(obj["column"_str], pos.column))
        return false;
    out = Some(pos);
    return true;
}
auto selector(const Json &obj, Selector &out) -> bool {
    if (obj.get("role"_str)) {
        SemanticsRole role {};
        if (!named(obj["role"_str], roles, role))
            return false;
        out.role = Some(role);
    }
    if (obj.get("label"_str)) {
        const auto label = obj["label"_str].as_str();
        if (!label)
            return false;
        out.label = Some(String::make(*label));
    }
    return true;
}
auto query(const Json &obj, Match &out) -> bool {
    if (!only(obj, "role"_str, "label"_str, "position"_str, "within"_str) || !selector(obj, out.target))
        return false;
    if (obj.get("within"_str)) {
        const auto &scope = obj["within"_str];
        Selector inner;
        if (scope.get("ref"_str)) {
            if (!only(scope, "ref"_str) || !token_value(scope["ref"_str], 'n', inner.ref))
                return false;
        } else if (!only(scope, "role"_str, "label"_str) || !selector(scope, inner) || (!inner.role && !inner.label))
            return false;
        out.within = Some(rstd::move(inner));
    }
    return !obj.get("position"_str) || position(obj["position"_str], out.position);
}
auto state(const Json &obj, Condition &out) -> bool {
    if (!only(obj, "enabled"_str, "focused"_str, "checked"_str, "selected"_str, "expanded"_str, "indeterminate"_str, "hasProgress"_str, "hasAction"_str, "lacksAction"_str, "value"_str))
        return false;
    auto flag = [&](Name key, Option<bool> &field) {
        if (!obj.get(key))
            return true;
        field = obj[key].as_bool();
        return field.is_some();
    };
    auto action = [&](Name key, Option<SemanticsAction> &field) {
        if (!obj.get(key))
            return true;
        SemanticsAction value {};
        if (!named(obj[key], actions, value))
            return false;
        field = Some(value);
        return true;
    };
    if (obj.get("value"_str)) {
        const auto value = obj["value"_str].as_str();
        if (!value)
            return false;
        out.value = Some(String::make(*value));
    }
    return flag("enabled"_str, out.enabled) && flag("focused"_str, out.focused) && flag("checked"_str, out.checked) &&
           flag("selected"_str, out.selected) && flag("expanded"_str, out.expanded) &&
           flag("indeterminate"_str, out.indeterminate) && flag("hasProgress"_str, out.has_progress) &&
           action("hasAction"_str, out.has_action) && action("lacksAction"_str, out.lacks_action);
}
auto conditions(const Json &obj, Vec<Condition> &out) -> bool {
    if (!only(obj, "all"_str))
        return false;
    const auto all = obj["all"_str].as_array();
    if (!all || (*all)->is_empty() || (*all)->len() > usize(32))
        return false;
    for (const auto &entry : **all) {
        Condition c;
        if (!only(entry, "match"_str, "count"_str, "state"_str) || !query(entry["match"_str], c.match) ||
            (entry.get("count"_str) && !natural(entry["count"_str], c.count, 0, 1)) ||
            (entry.get("state"_str) && (!c.count || !state(entry["state"_str], c))))
            return false;
        out.push(rstd::move(c));
    }
    return true;
}
auto arguments(const Json &args, Command &out) -> bool {
    if (!args.is_object() || (args.get("window"_str) && !token_value(args["window"_str], 'w', out.window)))
        return false;
    out.timeout_ms = 5000;
    if (out.tool == Tool::Snapshot || out.tool == Tool::Inspect) {
        if (args.get("cursor"_str))
            return out.window && only(args, "window"_str, "cursor"_str) && token_value(args["cursor"_str], 'c', out.cursor);
        if (!only(args, "window"_str, "limit"_str, "match"_str) ||
            (args.get("limit"_str) && !natural(args["limit"_str], out.limit, 1, 512)))
            return false;
        return !args.get("match"_str) || (out.tool == Tool::Snapshot && query(args["match"_str], out.match));
    }
    if (!out.window || (args.get("timeoutMs"_str) && !natural(args["timeoutMs"_str], out.timeout_ms, 1, 60000)))
        return false;
    if (out.tool == Tool::Wait)
        return only(args, "window"_str, "timeoutMs"_str, "after"_str, "expect"_str) &&
               (!args.get("after"_str) || token_value(args["after"_str], 's', out.after)) &&
               conditions(args["expect"_str], out.expect);
    if (!only(args, "window"_str, "ref"_str, "action"_str, "timeoutMs"_str, "position"_str, "expect"_str) ||
        !token_value(args["ref"_str], 'n', out.ref) || !named(args["action"_str], actions, out.action))
        return false;
    if (out.action == SemanticsAction::ScrollToPosition) {
        if (!position(args["position"_str], out.position))
            return false;
    } else if (args.get("position"_str))
        return false;
    return !args.get("expect"_str) || conditions(args["expect"_str], out.expect);
}

auto strings(auto... names) -> Json {
    Array values;
    (values.push(text(names)), ...);
    return Json::Array(rstd::move(values));
}
auto type(Name kind) -> Json {
    auto out = object();
    out["type"_str] = text(kind);
    return out;
}
auto closed() -> Json {
    auto out = type("object"_str);
    out["additionalProperties"_str] = Json::Bool(false);
    return out;
}
auto enumeration(const auto &names) -> Json {
    auto out = type("string"_str);
    Array values;
    for (auto name : names)
        values.push(text(name));
    out["enum"_str] = Json::Array(rstd::move(values));
    return out;
}
auto range(unsigned lo, unsigned hi) -> Json {
    auto out = type("integer"_str);
    out["minimum"_str] = integer(lo);
    out["maximum"_str] = integer(hi);
    return out;
}
auto position_schema() -> Json {
    auto out = closed();
    out["properties"_str]["row"_str] = range(0, 0xffffffffu);
    out["properties"_str]["column"_str] = range(0, 0xffffffffu);
    out["required"_str] = strings("row"_str, "column"_str);
    return out;
}
auto match_schema() -> Json {
    auto out = closed();
    auto &props = out["properties"_str];
    props["role"_str] = enumeration(roles);
    props["label"_str] = type("string"_str);
    auto within = out.clone();
    within["properties"_str]["ref"_str] = type("string"_str);
    within["minProperties"_str] = integer(1);
    within["if"_str]["required"_str] = strings("ref"_str);
    within["then"_str]["maxProperties"_str] = integer(1);
    props["within"_str] = rstd::move(within);
    props["position"_str] = position_schema();
    return out;
}
auto expect_schema() -> Json {
    auto state = closed();
    auto &fields = state["properties"_str];
    constexpr Name flags[] = { "enabled"_str, "focused"_str, "checked"_str, "selected"_str, "expanded"_str, "indeterminate"_str, "hasProgress"_str };
    for (auto flag : flags)
        fields[flag] = type("boolean"_str);
    fields["value"_str] = type("string"_str);
    fields["hasAction"_str] = enumeration(actions);
    fields["lacksAction"_str] = enumeration(actions);
    auto item = closed();
    item["properties"_str]["match"_str] = match_schema();
    item["properties"_str]["state"_str] = rstd::move(state);
    item["properties"_str]["count"_str] = range(0, 1);
    item["required"_str] = strings("match"_str);
    item["if"_str]["required"_str] = strings("state"_str);
    item["then"_str]["properties"_str]["count"_str]["const"_str] = integer(1);
    auto all = type("array"_str);
    all["items"_str] = rstd::move(item);
    all["minItems"_str] = integer(1);
    all["maxItems"_str] = integer(32);
    auto out = closed();
    out["properties"_str]["all"_str] = rstd::move(all);
    out["required"_str] = strings("all"_str);
    return out;
}
auto input_schema(Tool tool) -> Json {
    auto out = closed();
    auto &props = out["properties"_str];
    props["window"_str] = type("string"_str);
    if (tool == Tool::Snapshot || tool == Tool::Inspect) {
        props["limit"_str] = range(1, 512);
        props["cursor"_str] = type("string"_str);
        if (tool == Tool::Snapshot)
            props["match"_str] = match_schema();
        out["if"_str]["required"_str] = strings("cursor"_str);
        out["then"_str]["required"_str] = strings("window"_str);
        out["then"_str]["maxProperties"_str] = integer(2);
    } else {
        props["timeoutMs"_str] = range(1, 60000);
        props["expect"_str] = expect_schema();
        if (tool == Tool::Act) {
            props["ref"_str] = type("string"_str);
            props["action"_str] = enumeration(actions);
            props["position"_str] = position_schema();
            out["required"_str] = strings("window"_str, "ref"_str, "action"_str);
            out["if"_str]["properties"_str]["action"_str]["const"_str] = text("scrollToPosition"_str);
            out["then"_str]["required"_str] = strings("position"_str);
            out["else"_str]["not"_str]["required"_str] = strings("position"_str);
        } else {
            props["after"_str] = type("string"_str);
            out["required"_str] = strings("window"_str, "expect"_str);
        }
    }
    return out;
}
auto node_schema(bool inspection, bool visual) -> Json {
    auto item = type("object"_str);
    auto &props = item["properties"_str];
    auto key = inspection ? "object"_str : "ref"_str;
    props[key] = type("string"_str);
    props["parent"_str]["type"_str] = strings("string"_str, "null"_str);
    props["bounds"_str] = type("array"_str);
    props["bounds"_str]["minItems"_str] = integer(4);
    props["bounds"_str]["maxItems"_str] = integer(4);
    props["bounds"_str]["items"_str] = type("number"_str);
    props["enabled"_str] = type("boolean"_str);
    if (visual) {
        props["visible"_str] = type("boolean"_str);
        props["hitTestVisible"_str] = type("boolean"_str);
        props["layoutRect"_str] = props["bounds"_str].clone();
        props["layoutSlot"_str] = props["bounds"_str].clone();
        auto &measurement = props["measurement"_str];
        measurement = type("object"_str);
        auto &fields = measurement["properties"_str];
        fields["reason"_str] = enumeration(measure_reasons);
        fields["frame"_str] = type("object"_str);
        fields["modifiers"_str] = type("array"_str);
        fields["queries"_str] = type("array"_str);
        fields["allocations"_str] = type("array"_str);
        fields["truncated"_str] = type("boolean"_str);
        measurement["description"_str] = text("Latest successful measurement. Input and content are [minWidth, maxWidth, minHeight, maxHeight], null is unbounded. Output is [width, height]. Modifier and child indices start at zero."_str);
        props["reason"_str] = type("string"_str);
        item["required"_str] = strings(key, "parent"_str, "bounds"_str, "enabled"_str, "visible"_str, "reason"_str);
    } else {
        props["focused"_str] = type("boolean"_str);
        props["role"_str] = enumeration(roles);
        props["label"_str] = type("string"_str);
        props["actions"_str] = type("array"_str);
        props["actions"_str]["items"_str] = enumeration(actions);
        props["position"_str] = position_schema();
        item["required"_str] = strings(key, "parent"_str, "bounds"_str, "enabled"_str, "focused"_str, "role"_str, "label"_str, "actions"_str);
    }
    return item;
}
auto output_schema(Tool tool) -> Json {
    auto out = type("object"_str);
    auto &p = out["properties"_str];
    p["schemaVersion"_str]["const"_str] = integer(1);
    p["error"_str] = type("string"_str);
    p["dispatch"_str] = type("string"_str);
    p["window"_str] = type("string"_str);
    p["sample"_str] = type("string"_str);
    p["revision"_str] = type("string"_str);
    p["surface"_str] = type("object"_str);
    p["nodes"_str] = type("array"_str);
    p["nodes"_str]["items"_str] = node_schema(tool == Tool::Inspect, false);
    p["matched"_str] = type("integer"_str);
    p["truncated"_str] = type("boolean"_str);
    p["cursor"_str] = type("string"_str);
    if (tool == Tool::Act) {
        p["barrier"_str] = type("string"_str);
        p["handled"_str] = type("boolean"_str);
    } else if (tool == Tool::Inspect) {
        p["layout"_str] = type("array"_str);
        p["layout"_str]["items"_str] = node_schema(true, true);
        p["frame"_str]["type"_str] = strings("object"_str, "null"_str);
        p["frame"_str]["required"_str] = strings("id"_str, "sceneSession"_str, "sceneRevision"_str, "uiRevision"_str, "surfaceGeneration"_str);
    }
    out["required"_str] = strings("schemaVersion"_str);
    out["if"_str]["not"_str]["required"_str] = strings("error"_str);
    out["then"_str]["required"_str] = tool == Tool::Inspect
                                          ? strings("window"_str, "sample"_str, "revision"_str, "surface"_str, "nodes"_str, "matched"_str, "truncated"_str, "layout"_str, "frame"_str)
                                          : strings("window"_str, "sample"_str, "revision"_str, "surface"_str, "nodes"_str, "matched"_str, "truncated"_str);
    return out;
}

auto allowed(Tool tool, bool write, bool inspect) -> bool {
    if (inspect)
        return tool == Tool::Inspect;
    return tool != Tool::Inspect && (write || tool != Tool::Act);
}
auto list_tools(bool write, bool inspect) -> Json {
    Array entries;
    for (const auto &tool : tools) {
        if (!allowed(tool.tool, write, inspect))
            continue;
        auto entry = object();
        entry["name"_str] = text(tool.name);
        entry["description"_str] = text(tool.description);
        entry["inputSchema"_str] = input_schema(tool.tool);
        entry["outputSchema"_str] = output_schema(tool.tool);
        entry["annotations"_str]["readOnlyHint"_str] = Json::Bool(tool.tool != Tool::Act);
        entries.push(rstd::move(entry));
    }
    auto out = object();
    out["tools"_str] = Json::Array(rstd::move(entries));
    return out;
}
auto versions() -> Json { return strings(modern, legacy); }
auto discover(bool current) -> Json {
    auto result = object();
    auto info = object();
    info["name"_str] = text("vui-debug"_str);
    info["version"_str] = text("0.1.4"_str);
    if (current) {
        result["supportedVersions"_str] = versions();
        result["_meta"_str]["io.modelcontextprotocol/serverInfo"_str] = rstd::move(info);
    } else {
        result["protocolVersion"_str] = text(legacy);
        result["serverInfo"_str] = rstd::move(info);
    }
    result["capabilities"_str]["tools"_str]["listChanged"_str] = Json::Bool(false);
    return result;
}

auto bounds(Rect rect) -> Json {
    Array values;
    values.push(number(rect.x));
    values.push(number(rect.y));
    values.push(number(rect.width));
    values.push(number(rect.height));
    return Json::Array(rstd::move(values));
}
auto semantic(const Item &item, bool inspection) -> Json {
    auto out = object();
    if (inspection) {
        out["object"_str] = token("d"_str, item.object);
        out["parent"_str] = token("d"_str, item.parent);
    } else {
        out["ref"_str] = token("n"_str, item.ref);
        out["parent"_str] = token("n"_str, item.parent);
    }
    const auto &p = item.properties;
    out["role"_str] = text(roles[unsigned(p.role)]);
    out["label"_str] = text(p.label.as_str());
    out["enabled"_str] = Json::Bool(item.enabled);
    out["focused"_str] = Json::Bool(item.focused);
    out["bounds"_str] = bounds(item.bounds);
    Array available;
    unsigned index {};
    for (auto name : actions) {
        if (p.actions & semantics_action_mask(SemanticsAction(index)))
            available.push(text(name));
        ++index;
    }
    out["actions"_str] = Json::Array(rstd::move(available));
    if (!p.value.is_empty() || p.role == SemanticsRole::TextField)
        out["value"_str] = text(p.value.as_str());
    if (p.checked)
        out["checked"_str] = Json::Bool(*p.checked);
    if (p.selected)
        out["selected"_str] = Json::Bool(*p.selected);
    if (p.expanded)
        out["expanded"_str] = Json::Bool(*p.expanded);
    if (p.indeterminate || p.checked || p.progress)
        out["indeterminate"_str] = Json::Bool(p.indeterminate);
    if (p.progress) {
        auto &v = out["progress"_str];
        v["minimum"_str] = number(p.progress->minimum);
        v["maximum"_str] = number(p.progress->maximum);
        if (p.progress->value)
            v["value"_str] = number(*p.progress->value);
    }
    if (p.collection) {
        auto &v = out["collection"_str];
        v["horizontal"_str] = Json::Bool(p.collection->horizontal);
        if (p.collection->rows)
            v["rows"_str] = integer(*p.collection->rows);
        if (p.collection->columns)
            v["columns"_str] = integer(*p.collection->columns);
    }
    if (p.collection_position) {
        out["position"_str]["row"_str] = integer(p.collection_position->row);
        out["position"_str]["column"_str] = integer(p.collection_position->column);
    }
    return out;
}
auto constraints(LayoutConstraints limits) -> Json {
    Array values;
    values.push(number(limits.min_width));
    values.push(limits.max_width ? number(*limits.max_width) : Json::Null());
    values.push(number(limits.min_height));
    values.push(limits.max_height ? number(*limits.max_height) : Json::Null());
    return Json::Array(rstd::move(values));
}
auto dimensions(Size size) -> Json {
    Array values;
    values.push(number(size.width));
    values.push(number(size.height));
    return Json::Array(rstd::move(values));
}
auto boundary(const LayoutBoundary &value) -> Json {
    auto out = object();
    out["input"_str] = constraints(value.input);
    out["content"_str] = constraints(value.content);
    out["output"_str] = dimensions(value.output);
    if (value.limits.width != sizing::SizeLimit::None)
        out["widthLimit"_str] = text(size_limits[unsigned(value.limits.width)]);
    if (value.limits.height != sizing::SizeLimit::None)
        out["heightLimit"_str] = text(size_limits[unsigned(value.limits.height)]);
    return out;
}
auto measurement(const LayoutMeasurement &sample) -> Json {
    auto out = object();
    out["reason"_str] = text(measure_reasons[unsigned(sample.reason)]);
    out["frame"_str] = boundary(sample.frame);
    Array modifiers, queries, allocations;
    for (const auto &modifier : sample.modifiers)
        modifiers.push(boundary(modifier));
    for (const auto &query : sample.queries) {
        auto item = object();
        if (query.modifier)
            item["modifier"_str] = integer(query.modifier->to_primitive());
        if (query.child)
            item["child"_str] = integer(query.child->to_primitive());
        item["input"_str] = constraints(query.input);
        if (query.axis) {
            const bool width = *query.axis == IntrinsicAxis::Width;
            item["axis"_str] = text(width ? "width"_str : "height"_str);
            item["result"_str] = number(width ? query.output.width : query.output.height);
        } else {
            item["axis"_str] = text("probe"_str);
            item["result"_str] = dimensions(query.output);
        }
        queries.push(rstd::move(item));
    }
    for (const auto &allocation : sample.allocations) {
        auto item = object();
        item["child"_str] = integer(allocation.child.to_primitive());
        item["weight"_str] = number(allocation.weight);
        item["share"_str] = number(allocation.share);
        item["fill"_str] = Json::Bool(allocation.fill);
        allocations.push(rstd::move(item));
    }
    out["modifiers"_str] = Json::Array(rstd::move(modifiers));
    out["queries"_str] = Json::Array(rstd::move(queries));
    out["allocations"_str] = Json::Array(rstd::move(allocations));
    out["truncated"_str] = Json::Bool(sample.truncated);
    return out;
}
auto inspection_data(const Reply &reply, Json &out) -> void {
    Array layout;
    for (const auto &visual : reply.layout) {
        auto item = object();
        item["object"_str] = token("d"_str, visual.object);
        item["parent"_str] = token("d"_str, visual.parent);
        item["enabled"_str] = Json::Bool(visual.enabled);
        item["visible"_str] = Json::Bool(visual.visible);
        item["bounds"_str] = bounds(visual.bounds);
        item["layoutRect"_str] = bounds(visual.layout_rect);
        if (visual.layout_slot)
            item["layoutSlot"_str] = bounds(*visual.layout_slot);
        if (visual.measurement)
            item["measurement"_str] = measurement(*visual.measurement);
        item["hitTestVisible"_str] = Json::Bool(visual.hit_test_visible);
        item["reason"_str] = text(visual.reason.as_str());
        layout.push(rstd::move(item));
    }
    out["layout"_str] = Json::Array(rstd::move(layout));
    if (reply.frame) {
        auto &f = out["frame"_str];
        f["id"_str] = token("f"_str, reply.frame->id);
        f["sceneSession"_str] = token("t"_str, reply.frame->scene_session);
        f["sceneRevision"_str] = token("r"_str, reply.frame->scene_revision);
        f["uiRevision"_str] = token("r"_str, reply.frame->ui_revision);
        f["surfaceGeneration"_str] = token("g"_str, reply.frame->surface_generation);
    } else
        out["frame"_str] = Json::Null();
}
auto dispatch_name(Dispatch status) -> Name {
    switch (status) {
    case Dispatch::Handled:
        return "handled"_str;
    case Dispatch::Rejected:
        return "rejected"_str;
    case Dispatch::Unknown:
        return "unknown"_str;
    case Dispatch::NotStarted:
        return "not_started"_str;
    }
    return "unknown"_str;
}
auto payload(const Reply &reply) -> Json {
    auto out = object();
    if (reply.window)
        out["window"_str] = token("w"_str, reply.window);
    if (reply.sample)
        out["sample"_str] = token("s"_str, reply.sample);
    if (reply.barrier)
        out["barrier"_str] = token("s"_str, reply.barrier);
    if (reply.dispatch != Dispatch::NotStarted || !reply.error.is_empty())
        out["dispatch"_str] = text(dispatch_name(reply.dispatch));
    if (reply.dispatch == Dispatch::Handled || reply.dispatch == Dispatch::Rejected)
        out["handled"_str] = Json::Bool(reply.dispatch == Dispatch::Handled);
    if (!reply.error.is_empty()) {
        out["error"_str] = text(reply.error.as_str());
        return out;
    }
    out["revision"_str] = token("r"_str, reply.revision);
    out["surface"_str]["generation"_str] = token("g"_str, reply.generation);
    out["surface"_str]["width"_str] = number(reply.size.width);
    out["surface"_str]["height"_str] = number(reply.size.height);
    out["surface"_str]["unit"_str] = text("logical"_str);
    out["matched"_str] = integer(reply.matched);
    out["truncated"_str] = Json::Bool(reply.truncated);
    if (reply.cursor)
        out["cursor"_str] = token("c"_str, reply.cursor);
    Array nodes;
    for (const auto &node : reply.nodes)
        nodes.push(semantic(node, reply.inspection));
    out["nodes"_str] = Json::Array(rstd::move(nodes));
    if (reply.inspection)
        inspection_data(reply, out);
    return out;
}

auto result(Json data) -> Json {
    data["schemaVersion"_str] = integer(1);
    auto block = object();
    block["type"_str] = text("text"_str);
    block["text"_str] = Json::String(rstd::json::to_string(data));
    Array content;
    content.push(rstd::move(block));
    auto out = object();
    out["isError"_str] = Json::Bool(bool(data.get("error"_str)));
    out["content"_str] = Json::Array(rstd::move(content));
    out["structuredContent"_str] = rstd::move(data);
    return out;
}

// IDs are serialized once on receipt to preserve the distinction between numeric and string IDs.
auto envelope(Name id, Json data, bool current, bool failure = false) -> String {
    if (current && !failure)
        data["resultType"_str] = text("complete"_str);
    auto line = "{\"jsonrpc\":\"2.0\",\"id\":"_Str;
    line.push_str(id);
    line.push_str(failure ? ",\"error\":"_str : ",\"result\":"_str);
    line.push_str(rstd::json::to_string(data).as_str());
    line.push_str("}"_str);
    return line;
}
auto fault(Name id, int code, Name message, Option<Json> detail = {}) -> Parsed {
    auto out = object();
    out["code"_str] = Json::Number(rstd::json::Number::from_i64(i64(code)));
    out["message"_str] = text(message);
    if (detail)
        out["data"_str] = detail.unwrap();
    return { .response = envelope(id, rstd::move(out), false, true), .id = String::make(id) };
}
auto valid_id(const Json &id) -> bool { return id.is_string() || id.is_i64() || id.is_u64(); }
auto client_info(const Json &data) -> bool {
    return data["name"_str].is_string() && data["version"_str].is_string();
}
} // namespace

auto Protocol::complete(Name id, Reply reply) const -> String {
    auto line = envelope(id, result(payload(reply)), mode_ == Mode::Modern);
    if (line.len() >= max_reply_bytes)
        return error(id, "budget_exceeded"_str, dispatch_name(reply.dispatch));
    return line;
}
auto Protocol::error(Name id, Name reason, Name dispatch) const -> String {
    auto data = object();
    data["error"_str] = text(reason);
    data["dispatch"_str] = text(dispatch);
    return envelope(id, result(rstd::move(data)), mode_ == Mode::Modern);
}

auto Protocol::parse(slice<u8> line) -> Parsed {
    auto parsed = rstd::json::from_slice(line, { .reject_duplicate_keys = true, .reject_integer_overflow = true, .max_depth = usize(32) });
    if (!parsed)
        return fault("null"_str, -32700, "Parse error"_str);
    const Json &request = *parsed;
    const auto &method = request["method"_str];
    const auto &params = request["params"_str];
    if (!request.is_object() || !(request["jsonrpc"_str] == "2.0"_str) || !method.is_string())
        return fault("null"_str, -32600, "Invalid Request"_str);
    if (!request.get("id"_str)) {
        if (method == "notifications/initialized"_str && mode_ == Mode::Negotiated)
            mode_ = Mode::Legacy;
        if (method == "notifications/cancelled"_str && valid_id(params["requestId"_str]))
            return { .id = rstd::json::to_string(params["requestId"_str]), .cancel = true };
        return {};
    }
    if (!valid_id(request["id"_str]))
        return fault("null"_str, -32600, "invalid id"_str);
    auto key = rstd::json::to_string(request["id"_str]);
    const auto id = key.as_str();
    auto respond = [&](Json data) -> Parsed {
        auto answer = envelope(id, rstd::move(data), mode_ == Mode::Modern);
        return { .response = rstd::move(answer), .id = rstd::move(key) };
    };
    if (request.get("params"_str) && !params.is_object())
        return fault(id, -32602, "expected params object"_str);
    if (method == "initialize"_str) {
        if (mode_ != Mode::New)
            return fault(id, -32600, "already initialized"_str);
        if (!params["protocolVersion"_str].is_string() || !params["capabilities"_str].is_object() || !client_info(params["clientInfo"_str]))
            return fault(id, -32602, "invalid initialize params"_str);
        mode_ = Mode::Negotiated;
        return respond(discover(false));
    }
    if (mode_ == Mode::New || mode_ == Mode::Modern) {
        const auto &meta = params["_meta"_str];
        const auto &version = meta["io.modelcontextprotocol/protocolVersion"_str];
        if (!version.is_string() || !meta["io.modelcontextprotocol/clientCapabilities"_str].is_object() ||
            (meta.get("io.modelcontextprotocol/clientInfo"_str) && !client_info(meta["io.modelcontextprotocol/clientInfo"_str])))
            return fault(id, -32602, "expected MCP version and client capabilities in params._meta"_str);
        if (!(version == modern)) {
            auto detail = object();
            detail["supported"_str] = versions();
            detail["requested"_str] = version.clone();
            return fault(id, -32022, "Unsupported protocol version"_str, Some(rstd::move(detail)));
        }
        mode_ = Mode::Modern;
        if (method == "server/discover"_str)
            return respond(discover(true));
    }
    if (method == "ping"_str)
        return respond(object());
    if (mode_ == Mode::Negotiated)
        return fault(id, -32002, "send notifications/initialized first"_str);
    if (method == "tools/list"_str) {
        if (params.get("cursor"_str))
            return fault(id, -32602, "invalid tool cursor"_str);
        return respond(list_tools(write_, inspect_));
    }
    if (!(method == "tools/call"_str))
        return fault(id, -32601, "Method not found"_str);
    for (const auto &tool : tools) {
        if (!(params["name"_str] == tool.name) || !allowed(tool.tool, write_, inspect_))
            continue;
        Command command { .tool = tool.tool };
        if (!(params.get("arguments"_str) ? arguments(params["arguments"_str], command) : arguments(object(), command)))
            return { .response = error(id, "invalid_arguments"_str, "not_started"_str), .id = rstd::move(key) };
        return { .command = Some(rstd::move(command)), .id = rstd::move(key) };
    }
    return fault(id, -32602, "unknown tool"_str);
}
} // namespace vui::debug
