export module vui:input.hit_test;
import :document.interface;
using namespace rstd::prelude;

export namespace vui {
struct HitResult {
    UiId target;
    Point local;
    Serial ui_revision {};
    Vec<UiId> path;
};
class HitTest {
    static void observe_node(auto &observe, const UiVisual &node, Point local, bool on_hit_path) {
        if constexpr (requires { observe(node, local, on_hit_path); })
            observe(node, local, on_hit_path);
        else if constexpr (requires { observe(node.id); })
            if (node.layout_bounds.contains(local))
                observe(node.id);
    }

    template <class Snapshot>
    static auto target(const Snapshot &update, UiId id, Point parent_point, const auto &include,
                       auto &observe, const auto &self)
        -> Option<UiId> {
        if (!include(id))
            return None();
        const auto *node = update.get(id);
        if (!node || !node->properties.visible || !node->enabled || !node->hit_test_visible)
            return None();
        auto inverse = node->properties.transform.inverse();
        if (inverse.is_none())
            return None();
        auto local = inverse->map(parent_point);
        if (!finite(local.x) || !finite(local.y))
            return None();
        if (node->properties.clip.enabled) {
            auto coordinates = node->properties.clip_transform.inverse();
            if (coordinates.is_none() || !node->properties.clip.contains(coordinates->map(local)))
                return None();
        }
        if (node->properties.layout_clip.enabled) {
            auto coordinates = node->properties.layout_clip_transform.inverse();
            if (coordinates.is_none() || !node->properties.layout_clip.contains(coordinates->map(local)))
                return None();
        }
        const auto children = node->stacking_order();
        if (!children.is_empty() && (!node->modifier_hit ||
                                     node->modifier_hit->inside_clips(local, node->modifier_hit->clips.len()))) {
            if (auto to_child_space = node->child_space_transform().inverse()) {
                const auto child_point = to_child_space->map(local);
                for (auto i = children.len(); i > usize(); --i) {
                    auto hit = target(update, children[i - usize(1)], child_point, include, observe, self);
                    if (hit.is_some()) {
                        observe_node(observe, *node, local, true);
                        return hit;
                    }
                }
            }
        }
        const bool ordinary = node->hit_self && node->layout_bounds.contains(local) &&
                              (!node->text_links_revision || node->text_links.selectable() || node->text_link_at(local).is_some());
        const bool hit = self(*node, local, ordinary);
        observe_node(observe, *node, local, hit);
        return hit ? Some(UiId(id)) : None<UiId>();
    }

  public:
    template <class Snapshot>
    static auto target_at(const Snapshot &update, Point point) -> Option<UiId> {
        return target_at(update, point, [](UiId) {
            return true;
        });
    }
    template <class Snapshot>
    static auto target_at(const Snapshot &update, Point point, const auto &include) -> Option<UiId> {
        empty ignore;
        return target_at_observing(update, point, include, ignore);
    }
    // Observe bounded nodes encountered before the normal hit, without changing that hit.
    template <class Snapshot>
    static auto target_at_observing(const Snapshot &update, Point point, const auto &include, auto &observe)
        -> Option<UiId> {
        return target_at_observing(update, point, include, observe, [](const UiVisual &node, Point local, bool ordinary) {
            if (ordinary)
                return true;
            if (node.modifier_hit)
                for (const auto &region : node.modifier_hit->regions)
                    if (region.accepts_input && node.modifier_hit->contains(region, local))
                        return true;
            return false;
        });
    }
    static auto at_modifier(const InputSnapshot &update, UiId target, NodeStateKey role, Point point) -> bool {
        const auto *node = update.get(target);
        const auto *region = node && node->modifier_hit ? node->modifier_hit->find(role) : nullptr;
        if (!region)
            return false;
        auto to_surface = update.local_to_surface(target);
        auto to_host = to_surface ? to_surface->inverse() : None<Transform>();
        return to_host && node->modifier_hit->contains(*region, to_host->map(point));
    }
    template <class Snapshot>
    static auto target_at_observing(const Snapshot &update, Point point, const auto &include, auto &observe,
                                    const auto &self) -> Option<UiId> {
        if (!finite(point.x) || !finite(point.y) || update.root().is_none())
            return None();
        return target(update, *update.root(), point, include, observe, self);
    }
    template <class Snapshot>
    static auto at(const Snapshot &update, Point point) -> Option<HitResult> {
        if (!finite(point.x) || !finite(point.y) || update.root().is_none())
            return None();
        auto hit = target_at(update, point);
        if (hit.is_none())
            return None();
        auto matrix = update.local_to_surface(*hit);
        if (matrix.is_err())
            return None();
        auto inverse = matrix.unwrap().inverse();
        if (inverse.is_none())
            return None();
        Vec<UiId> route;
        auto cursor = hit;
        while (cursor.is_some()) {
            route.push(UiId(*cursor));
            cursor = update.get(*cursor)->parent;
        }
        for (usize i {}; i < route.len() / usize(2); ++i)
            rstd::swap(route[i], route[route.len() - usize(1) - i]);
        return Some(HitResult { *hit, inverse->map(point), update.revision(), rstd::move(route) });
    }
};
} // namespace vui
