export module vui.debug:query;
import :types;
import vui;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::debug {
struct Selection {
    Vec<usize> indices;
    String error;
    bool waiting {};
};

struct Reference {
    const SemanticsSnapshot &snapshot;
    const SemanticsNode &node;

    auto current(const SemanticsSnapshot &state, const SemanticsNode &target) const -> bool {
        const auto &before = node.properties;
        const auto &now = target.properties;
        if (target.id != node.id || target.enabled != node.enabled || before.checked != now.checked ||
            before.selected != now.selected || before.expanded != now.expanded || before.indeterminate != now.indeterminate ||
            before.value.as_str() != now.value.as_str() || before.progress != now.progress)
            return false;
        auto *a = &node;
        auto *b = &target;
        for (;;) {
            if (a->parent != b->parent || a->properties.role != b->properties.role ||
                a->properties.label.as_str() != b->properties.label.as_str() ||
                a->properties.collection_position != b->properties.collection_position)
                return false;
            if (!a->parent)
                return true;
            a = snapshot.get(*a->parent);
            b = state.get(*b->parent);
            if (!a || !b)
                return false;
        }
    }
};

auto matches(const SemanticsNode &node, const Selector &selector) -> bool {
    return node.matches(selector.role, selector.label ? Some(selector.label->as_str()) : None<ref<str>>());
}

auto satisfies(const SemanticsNode &node, const Condition &condition) -> bool {
    const auto &p = node.properties;
    return (!condition.enabled || node.enabled == *condition.enabled) &&
           (!condition.focused || node.focused == *condition.focused) &&
           (!condition.checked || p.checked == condition.checked) &&
           (!condition.selected || p.selected == condition.selected) &&
           (!condition.expanded || p.expanded == condition.expanded) &&
           (!condition.indeterminate || p.indeterminate == *condition.indeterminate) &&
           (!condition.has_progress || p.progress.is_some() == *condition.has_progress) &&
           (!condition.has_action || (p.actions & semantics_action_mask(*condition.has_action))) &&
           (!condition.lacks_action || !(p.actions & semantics_action_mask(*condition.lacks_action))) &&
           (!condition.value || p.value.as_str() == condition.value->as_str());
}

auto select(const SemanticsSnapshot &state, const Match &match, const auto &lookup) -> Selection {
    Option<SemanticsId> scope;
    if (match.within) {
        const auto &ancestor = *match.within;
        if (ancestor.ref) {
            auto reference = lookup(ancestor.ref);
            if (!reference)
                return { .error = "stale_ref"_Str };
            const auto *node = state.get(reference->node.id);
            if (!node || !reference->current(state, *node))
                return { .error = "stale_ref"_Str };
            scope = Some(SemanticsId(node->id));
        } else {
            for (const auto &node : state.nodes()) {
                if (!matches(node, ancestor))
                    continue;
                if (scope)
                    return { .error = "ambiguous"_Str };
                scope = Some(SemanticsId(node.id));
            }
            if (!scope)
                return { .error = "scope_not_found"_Str };
        }
    }
    Selection result;
    rstd::collections::HashMap<SemanticsId, bool> in_scope;
    usize i {};
    for (const auto &node : state.nodes()) {
        const auto index = i++;
        // The projection emits parents before children. Avoid walking a deep parent chain for every match.
        if (scope) {
            if (node.id == *scope)
                in_scope.insert(node.id, true);
            if (!node.parent || !in_scope.get(*node.parent))
                continue;
            in_scope.insert(node.id, true);
        }
        if (!matches(node, match.target) || (match.position && match.position != node.properties.collection_position))
            continue;
        result.indices.push(usize(index));
    }
    return result;
}

auto evaluate(const SemanticsSnapshot &state, const Command &command, const auto &lookup) -> Selection {
    if (command.tool == Tool::Snapshot || command.tool == Tool::Inspect)
        return select(state, command.match, lookup);
    Selection result;
    for (const auto &condition : command.expect) {
        auto found = select(state, condition.match, lookup);
        if (!found.error.is_empty()) {
            if (found.error.as_str() == "scope_not_found"_str)
                return { .waiting = true };
            return found;
        }
        if (condition.count && found.indices.len() > usize(1))
            return { .error = "ambiguous"_Str };
        if (found.indices.len() != usize(condition.count))
            return { .waiting = true };
        if (condition.count) {
            const auto index = found.indices[usize()];
            if (!satisfies(state.nodes()[index], condition))
                return { .waiting = true };
            bool seen {};
            for (auto previous : result.indices)
                seen |= previous == index;
            if (!seen)
                result.indices.push(usize(index));
        }
    }
    return result;
}

auto reason_name(SemanticsOmissionReason reason) -> String {
    switch (reason) {
    case SemanticsOmissionReason::ExcludeSubtree:
        return "exclude_subtree"_Str;
    case SemanticsOmissionReason::Merged:
        return "merged"_Str;
    case SemanticsOmissionReason::OutOfScope:
        return "out_of_scope"_Str;
    case SemanticsOmissionReason::Clipped:
        return "clipped"_Str;
    case SemanticsOmissionReason::ClearDescendants:
        return "clear_descendants"_Str;
    case SemanticsOmissionReason::Invisible:
        return "invisible"_Str;
    case SemanticsOmissionReason::Sensitive:
        return {};
    }
    return {};
}

struct Sample {
    Serial window, sample, revision, generation;
    Size size;
    Option<FrameIdentity> frame;
};

struct Page {
    Serial peer, expires, cursor {};
    unsigned limit;
    Sample sample;
    SemanticsSnapshot state;
    Vec<usize> indices;
    bool inspection;
    usize offset {};
    Vec<Visual> layout;
    Vec<Serial> refs;
    rstd::collections::HashMap<UiId, Serial> objects;
    rstd::collections::HashMap<SemanticsId, Serial> parents;

    auto object(UiId node) const -> Serial {
        if (auto id = objects.get(node))
            return **id;
        return {};
    }

    void inspect(const InputSnapshot &input, slice<SemanticsOmission> omissions, Serial &sequence,
                 const Option<LayoutInspector> &inspector) {
        rstd::collections::HashMap<UiId, SemanticsOmissionReason> reasons;
        rstd::collections::HashSet<UiId> redacted;
        for (const auto &entry : omissions) {
            reasons.insert(entry.node, entry.reason);
            if (entry.reason == SemanticsOmissionReason::Sensitive) {
                // A parent's queries and allocations can expose the size of an omitted child.
                auto *node = input.get(entry.node);
                while (node && node->parent && redacted.insert(*node->parent))
                    node = input.get(*node->parent);
            }
        }
        for (const auto &visual : input.visuals()) {
            // The visual traversal visits a parent before its children.
            const auto reason = reasons.get(visual.id);
            if ((reason && **reason == SemanticsOmissionReason::Sensitive) ||
                (visual.parent && !object(*visual.parent)))
                continue;
            const auto id = ++sequence;
            objects.insert(visual.id, id);
            const auto bounds = visible_surface_bounds(input, visual.id, visual.layout_bounds);
            Visual out { id, visual.parent ? object(*visual.parent) : 0, bounds ? *bounds : Rect {}, bool(bounds), visual.enabled };
            out.layout_rect = visual.layout_rect;
            out.layout_slot = visual.layout_slot;
            out.hit_test_visible = visual.hit_test_visible;
            if (inspector && !redacted.contains(visual.id))
                out.measurement = inspector->get(visual.id);
            if (reason)
                out.reason = reason_name(**reason);
            layout.push(rstd::move(out));
        }
    }

    auto issue(Serial &sequence) -> Reply {
        const auto &s = sample;
        Reply out { .window = s.window, .sample = s.sample, .revision = s.revision, .generation = s.generation, .size = s.size, .matched = unsigned(indices.len().to_primitive()), .inspection = inspection };
        if (inspection)
            out.frame = s.frame;
        auto end = offset + usize(limit);
        if (inspection) {
            usize entries {};
            for (auto i = offset; i < layout.len() && i < end; ++i) {
                const auto &sample = layout[i].measurement;
                if (sample)
                    entries += usize(1) + sample->modifiers.len() + sample->queries.len() + sample->allocations.len();
                if (entries > usize(1024))
                    end = i;
            }
        }
        for (auto i = offset; i < indices.len() && i < end; ++i) {
            const auto &node = state.nodes()[indices[i]];
            const auto token = inspection ? Serial() : ++sequence;
            Serial parent {};
            if (node.parent) {
                if (auto entry = parents.get(*node.parent))
                    parent = **entry;
            }
            if (inspection)
                parents.insert(node.id, object(node.id.node));
            else {
                refs.push(Serial(token));
                parents.insert(node.id, token);
            }
            out.nodes.push(Item { token, parent, object(node.id.node), node.bounds, node.properties.clone(), node.enabled, node.focused });
        }
        for (auto i = offset; i < layout.len() && i < end; ++i)
            out.layout.push(rstd::move(layout[i]));
        offset = end;
        out.truncated = offset < indices.len() || offset < layout.len();
        cursor = out.cursor = out.truncated ? ++sequence : 0;
        return out;
    }

    auto lookup(Serial token, bool consume) -> Option<Reference> {
        for (usize i {}; i < refs.len(); ++i) {
            if (!token || refs[i] != token)
                continue;
            if (consume)
                refs[i] = 0;
            return Some(Reference { state, state.nodes()[indices[i]] });
        }
        return None();
    }
};
}
