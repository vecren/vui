export module vui.controls:back_stack;
import vui;
using namespace rstd::prelude;
using rstd::rc::Rc;
using rstd::rc::make_rc;

export namespace vui {
struct [[pmacro::derive("rstd::PartialEq", "rstd::Eq", "rstd::Hash")]] PageId {
    Serial value {};
};

inline auto new_page_id() -> PageId { return { new_session() }; }

enum class BackStackError { InvalidTarget,
                            StateWriteFailed };

template <class Route>
class BackStack {
  public:
    struct Entry {
        PageId id;
        Rc<const Route> route;
    };
    using Entries = Rc<const Vec<Entry>>;

    static auto create(state::Graph &graph, Route root) -> Result<BackStack, BackStackError> {
        Vec<Entry> entries;
        entries.push(make_entry(rstd::move(root)));
        auto source = graph.cell(freeze(rstd::move(entries)), Entries::ptr_eq);
        if (source.is_err())
            return Err(BackStackError::StateWriteFailed);
        return Ok(BackStack(source.unwrap()));
    }

    auto value() const -> state::Value<Entries> { return source_.value(); }

    auto push(Route route) -> Result<PageId, BackStackError> { return put(rstd::move(route), false); }
    auto replace(Route route) -> Result<PageId, BackStackError> { return put(rstd::move(route), true); }

    auto pop() -> Result<bool, BackStackError> {
        auto begun = begin_edit();
        if (begun.is_err())
            return Err(begun.unwrap_err());
        auto edit = begun.unwrap();
        const auto count = edit.current->len();
        if (count == usize(1))
            return Ok(false);
        return trim(edit, count - usize(1));
    }

    auto pop_to(PageId id) -> Result<bool, BackStackError> {
        auto begun = begin_edit();
        if (begun.is_err())
            return Err(begun.unwrap_err());
        auto edit = begun.unwrap();
        for (auto i = edit.current->len(); i != usize(0); --i)
            if ((*edit.current)[i - usize(1)].id == id)
                return trim(edit, i);
        return Err(BackStackError::InvalidTarget);
    }

  private:
    struct Edit {
        state::GraphUpdate update;
        Entries current;
    };

    state::Cell<Entries> source_;

    explicit BackStack(state::Cell<Entries> source) : source_(rstd::move(source)) {}

    static auto make_entry(Route &&route) -> Entry {
        return { new_page_id(), make_rc<Route>(rstd::move(route)).to_const() };
    }

    static auto freeze(Vec<Entry> entries) -> Entries { return make_rc<Vec<Entry>>(rstd::move(entries)).to_const(); }

    static auto copy_prefix(const Entries &current, usize count, usize capacity) -> Vec<Entry> {
        Vec<Entry> next;
        next.reserve(capacity);
        for (usize i {}; i < count; ++i) {
            const auto &entry = (*current)[i];
            next.push({ entry.id, entry.route });
        }
        return next;
    }

    auto begin_edit() -> Result<Edit, BackStackError> {
        if (!source_.owns())
            return Err(BackStackError::StateWriteFailed);
        auto begun = state::begin_update(value().graph());
        if (begun.is_err())
            return Err(BackStackError::StateWriteFailed);
        auto update = begun.unwrap();
        auto snapshot = update.read(source_);
        if (snapshot.is_err())
            return Err(BackStackError::StateWriteFailed);
        return Ok(Edit { rstd::move(update), snapshot.unwrap().value() });
    }

    auto publish(Edit &edit, Vec<Entry> next) -> Result<empty, BackStackError> {
        if (edit.update.set(source_, freeze(rstd::move(next))).is_err() || edit.update.commit().is_err())
            return Err(BackStackError::StateWriteFailed);
        return Ok(empty {});
    }

    auto put(Route &&route, bool replace_top) -> Result<PageId, BackStackError> {
        auto begun = begin_edit();
        if (begun.is_err())
            return Err(begun.unwrap_err());
        auto edit = begun.unwrap();
        const auto keep = edit.current->len() - usize(replace_top ? 1 : 0);
        auto next = copy_prefix(edit.current, keep, keep + usize(1));
        auto entry = make_entry(rstd::move(route));
        const auto id = entry.id;
        next.push(rstd::move(entry));
        auto result = publish(edit, rstd::move(next));
        if (result.is_err())
            return Err(result.unwrap_err());
        return Ok(id);
    }

    auto trim(Edit &edit, usize count) -> Result<bool, BackStackError> {
        if (edit.current->len() == count)
            return Ok(false);
        auto result = publish(edit, copy_prefix(edit.current, count, count));
        if (result.is_err())
            return Err(result.unwrap_err());
        return Ok(true);
    }
};
} // namespace vui
