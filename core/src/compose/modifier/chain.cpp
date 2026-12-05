module vui.compose;
import :modifier.chain;
import :runtime;

using namespace rstd::prelude;
using rstd::rc::Rc;

namespace vui::compose::detail {
namespace {
using Position = rstd::int64_t;

struct EditPoint {
    Position before, after;

    friend auto operator+(EditPoint a, EditPoint b) -> EditPoint { return { a.before + b.before, a.after + b.after }; }
    friend auto operator-(EditPoint a, EditPoint b) -> EditPoint { return { a.before - b.before, a.after - b.after }; }
};

struct EditRange {
    EditPoint begin, end;
    auto has_both_sides() const -> bool { return begin.before < end.before && begin.after < end.after; }
};

struct MiddleMatch {
    EditRange path;
    EditPoint first;
    Position count;
};

class ChainDiff {
    const Vec<Rc<AttachedBehaviorSlot>> &before_;
    Vec<rstd::any::TypeId> after_;
    Vec<Position> forward_, backward_;
    Position center_;

    auto diagonal(Position k) const -> usize { return usize(center_ + k); }

    auto search(const EditRange &range, EditPoint size, Position depth, bool reverse) -> Option<MiddleMatch> {
        auto &front = reverse ? backward_ : forward_;
        const auto &other = reverse ? forward_ : backward_;
        const auto delta = size.before - size.after;
        const auto opposite_depth = reverse ? depth : depth - 1;
        const bool can_meet = (delta % 2 == 0) == reverse;
        for (Position k = -depth; k <= depth; k += 2) {
            const bool insert = k == -depth || (k < depth && front[diagonal(k + 1)] > front[diagonal(k - 1)]);
            const auto x = insert ? front[diagonal(k + 1)] : front[diagonal(k - 1)] + 1;
            const EditPoint first { x, x - k };
            auto end = first;
            while (end.before < size.before && end.after < size.after) {
                const auto index = reverse ? range.end - end - EditPoint { 1, 1 } : range.begin + end;
                if (before_[usize(index.before)]->type != after_[usize(index.after)])
                    break;
                end = end + EditPoint { 1, 1 };
            }
            front[diagonal(k)] = end.before;
            const auto opposite_k = delta - k;
            if (!can_meet || opposite_k < -opposite_depth || opposite_k > opposite_depth ||
                end.before + other[diagonal(opposite_k)] < size.before)
                continue;

            // The middle path includes the preceding edit in the search direction.
            const EditPoint edit = depth == 0 ? EditPoint {} : insert ? EditPoint { 0, 1 }
                                                                      : EditPoint { 1, 0 };
            const auto from = first - edit;
            const auto count = end.before - first.before;
            if (reverse)
                return Some(MiddleMatch { { range.end - end, range.end - from }, range.end - end, count });
            return Some(MiddleMatch { { range.begin + from, range.begin + end }, range.begin + first, count });
        }
        return None();
    }

    auto middle(const EditRange &range) -> Option<MiddleMatch> {
        const auto size = range.end - range.begin;
        const auto limit = (size.before + size.after + 1) / 2;
        forward_[diagonal(1)] = backward_[diagonal(1)] = 0;
        for (Position depth {}; depth < limit; ++depth) {
            if (auto match = search(range, size, depth, false))
                return match;
            if (auto match = search(range, size, depth, true))
                return match;
        }
        return None();
    }

  public:
    ChainDiff(const Vec<Rc<AttachedBehaviorSlot>> &before, const Vec<BehaviorDeclaration> &after, usize prefix)
        : before_(before), center_(Position((before.len() + after.len() - prefix * usize(2)).to_primitive() + 1) / 2) {
        after_.reserve(after.len());
        for (const auto &declaration : after)
            after_.push(declaration.element->type());
        forward_.resize(usize(center_ * 2 + 1), 0);
        backward_.resize(usize(center_ * 2 + 1), 0);
    }

    void match(ModifierChainMatch &result) {
        const auto offset = Position(result.prefix.to_primitive());
        Vec<EditRange> pending;
        pending.push({ { offset, offset }, { Position(before_.len().to_primitive()), Position(after_.len().to_primitive()) } });
        while (auto range = pending.pop()) {
            const auto match = middle(*range);
            if (!match)
                continue;
            for (Position i {}; i < match->count; ++i)
                result.suffix[usize(match->first.after + i - offset)] = Some(usize(match->first.before + i));
            EditRange left { range->begin, match->path.begin };
            EditRange right { match->path.end, range->end };
            if (right.has_both_sides())
                pending.push(rstd::move(right));
            if (left.has_both_sides())
                pending.push(rstd::move(left));
        }
    }
};
}

auto match_modifier_chain(const Vec<Rc<AttachedBehaviorSlot>> &before, const Vec<BehaviorDeclaration> &after)
    -> ModifierChainMatch {
    ModifierChainMatch result {};
    if (before.len() == after.len()) {
        while (result.prefix < after.len() && before[result.prefix]->type == after[result.prefix].element->type())
            ++result.prefix;
    }
    if (result.prefix != before.len() && result.prefix != after.len()) {
        result.suffix.resize_with(after.len() - result.prefix, [] {
            return None<usize>();
        });
        ChainDiff diff(before, after, result.prefix);
        diff.match(result);
    }
    return result;
}
}
