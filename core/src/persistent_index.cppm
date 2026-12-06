export module vui:persistent_index;
import :types;
import :memory;
using namespace rstd::prelude;

export namespace vui::detail {
template <class T, MemoryKind Kind>
class PersistentIndex {
    using Value = rstd::sync::Arc<T>;
    static constexpr Index mask = 15;
    static constexpr unsigned step = 4;

    struct Node;
    using Link = rstd::sync::Arc<Node>;
    struct Node {
        Option<Link> children[mask + 1];
        Option<Value> values[mask + 1];
    };
    Option<Link> root_;
    unsigned shift_ {};

    static auto writable(Option<Link> &node, unsigned shift) -> Node & {
        Node next;
        if (node) {
            if (auto unique = node->get_mut())
                return **unique;
            const auto &previous = **node;
            if (shift) {
                for (Index i {}; i <= mask; ++i)
                    if (previous.children[i])
                        next.children[i] = Some(previous.children[i]->clone());
            } else {
                for (Index i {}; i <= mask; ++i)
                    if (previous.values[i])
                        next.values[i] = Some(previous.values[i]->clone());
            }
        }
        node = Some(Link::make_in(memory_allocator(Kind), rstd::move(next)));
        return **node->get_mut();
    }

    static void assign(Option<Link> &link, Index index, unsigned shift, Value value) {
        auto &node = writable(link, shift);
        const auto part = (index >> shift) & mask;
        if (shift)
            assign(node.children[part], index, shift - step, rstd::move(value));
        else
            node.values[part] = Some(rstd::move(value));
    }

    static void erase_present(Option<Link> &link, Index index, unsigned shift) {
        auto &node = writable(link, shift);
        const auto part = (index >> shift) & mask;
        if (shift) {
            erase_present(node.children[part], index, shift - step);
            for (const auto &child : node.children)
                if (child)
                    return;
        } else {
            node.values[part] = None();
            for (const auto &value : node.values)
                if (value)
                    return;
        }
        link = None();
    }

    template <class F>
    static void compare(const Option<Link> &before, unsigned before_shift,
                        const Option<Link> &after, unsigned after_shift,
                        unsigned shift, Index prefix, F &changed) {
        if ((!before && !after) ||
            (before && after && before_shift == after_shift && Link::ptr_eq(*before, *after)))
            return;
        if (shift == 0) {
            const Option<Value> empty_value;
            for (Index i {}; i <= mask; ++i) {
                const auto &old_value = before ? (*before)->values[i] : empty_value;
                const auto &new_value = after ? (*after)->values[i] : empty_value;
                if (bool(old_value) != bool(new_value) ||
                    (old_value && !Value::ptr_eq(*old_value, *new_value)))
                    changed(prefix | i);
            }
            return;
        }
        const Option<Link> empty_link;
        auto child = [&](const Option<Link> &link, unsigned depth, Index part) -> const Option<Link> & {
            if (!link)
                return empty_link;
            if (depth < shift)
                return part == 0 ? link : empty_link;
            return (*link)->children[part];
        };
        for (Index i {}; i <= mask; ++i)
            compare(child(before, before_shift, i), rstd::cmp::min(before_shift, shift - step), child(after, after_shift, i), rstd::cmp::min(after_shift, shift - step), shift - step, prefix | (i << shift), changed);
    }

    template <class F>
    static auto visit_values(const Node &node, unsigned shift, F &visit)
        -> decltype(visit(rstd::mtp::declval<const T &>())) {
        if (shift) {
            for (const auto &child : node.children)
                if (child)
                    if (auto result = visit_values(**child, shift - step, visit); result.is_err())
                        return result;
        } else {
            for (const auto &value : node.values)
                if (value)
                    if (auto result = visit(**value); result.is_err())
                        return result;
        }
        return Ok(empty {});
    }

  public:
    PersistentIndex() = default;
    PersistentIndex(const PersistentIndex &other)
        : root_(other.root_ ? Some(other.root_->clone()) : None<Link>()), shift_(other.shift_) {}
    auto operator=(const PersistentIndex &other) -> PersistentIndex & {
        if (this != &other) {
            root_ = other.root_ ? Some(other.root_->clone()) : None<Link>();
            shift_ = other.shift_;
        }
        return *this;
    }
    PersistentIndex(PersistentIndex &&) = default;
    auto operator=(PersistentIndex &&) -> PersistentIndex & = default;

    auto get(Index index) const -> const T * {
        if ((index >> shift_) > mask || !root_)
            return nullptr;
        const auto *node = &**root_;
        for (auto shift = shift_; shift != 0; shift -= step) {
            const auto &child = node->children[(index >> shift) & mask];
            if (!child)
                return nullptr;
            node = &**child;
        }
        const auto &value = node->values[index & mask];
        return value ? &**value : nullptr;
    }

    void set(Index index, T value) {
        while ((index >> shift_) > mask) {
            if (root_) {
                Node next;
                next.children[0] = rstd::move(root_);
                root_ = Some(Link::make_in(memory_allocator(Kind), rstd::move(next)));
            }
            shift_ += step;
        }
        assign(root_, index, shift_, Value::make_in(memory_allocator(Kind), rstd::move(value)));
    }

    auto erase(Index index) -> bool {
        if (!get(index))
            return false;
        erase_present(root_, index, shift_);
        if (!root_)
            shift_ = 0;
        return true;
    }

    template <class F>
    void diff(const PersistentIndex &before, F changed) const {
        compare(before.root_, before.shift_, root_, shift_, rstd::cmp::max(before.shift_, shift_), 0, changed);
    }

    template <class F>
    auto for_each(F &&visit) const -> decltype(visit(rstd::mtp::declval<const T &>())) {
        if (root_)
            return visit_values(**root_, shift_, visit);
        return Ok(empty {});
    }
};
} // namespace vui::detail
