export module vui.compose:statistics;
import :types;
import vui;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui::compose {
enum class LazyWindowCause { Normal,
                             ScrollMeasurement,
                             Mixed };

struct StatisticsOptions {
    usize max_sites { 4096 };
};

struct ScopeStatistics {
    rstd::source_location source;
    const char *name {};
    Serial visited {}, skipped {}, executed {}, speculative {};
};

struct LazyStatistics {
    rstd::source_location source;
    LazyWindowCause cause {};
    Serial requested {}, replaced {}, committed {}, reconciled {}, skipped {};
};

struct LazyContentStatistics {
    rstd::source_location source;
    bool speculative {};
    Serial created {}, reused {};
};

struct TransactionStatistics {
    Serial started {}, committed {}, failed {};
};

struct StatisticsSnapshot {
    Vec<ScopeStatistics> scopes;
    Vec<LazyStatistics> lazy;
    Vec<LazyContentStatistics> lazy_content;
    TransactionStatistics transactions;
    Serial omitted_sites {};
};
}

namespace vui::compose::detail {
struct StatisticsState {
    struct Site {
        rstd::uintptr_t file {}, function {}, name {};
        unsigned line {}, column {}, kind {};
        Site(rstd::source_location source, const char *label, unsigned detail = 0)
            : file(reinterpret_cast<rstd::uintptr_t>(source.file_name())),
              function(reinterpret_cast<rstd::uintptr_t>(source.function_name())),
              name(reinterpret_cast<rstd::uintptr_t>(label)), line(source.line()), column(source.column()), kind(detail) {}
        auto operator<(const Site &other) const -> bool {
            if (file != other.file)
                return file < other.file;
            if (line != other.line)
                return line < other.line;
            if (column != other.column)
                return column < other.column;
            if (function != other.function)
                return function < other.function;
            if (name != other.name)
                return name < other.name;
            return kind < other.kind;
        }
    };
    rstd::collections::BTreeMap<Site, ScopeStatistics> scopes;
    rstd::collections::BTreeMap<Site, LazyStatistics> lazy;
    rstd::collections::BTreeMap<Site, LazyContentStatistics> lazy_content;
    TransactionStatistics transactions;
    usize max_sites;
    Serial omitted_sites {};
    bool active { true };

    explicit StatisticsState(StatisticsOptions options) : max_sites(options.max_sites) {}

    template <class T>
    auto row(rstd::collections::BTreeMap<Site, T> &map, const Site &site, T initial) -> T * {
        if (!active)
            return nullptr;
        if (auto found = map.get_mut(site))
            return &**found;
        if (scopes.len() + lazy.len() + lazy_content.len() >= max_sites) {
            ++omitted_sites;
            return nullptr;
        }
        map.insert(site, rstd::move(initial));
        return &**map.get_mut(site);
    }

    auto window(rstd::source_location source, LazyWindowCause cause) -> LazyStatistics * {
        return row(lazy, Site(source, nullptr, unsigned(cause)), LazyStatistics { source, cause });
    }

    void provider(rstd::source_location source, bool speculative, bool created) {
        if (auto *entry = row(lazy_content, Site(source, nullptr, unsigned(speculative)),
                              LazyContentStatistics { source, speculative })) {
            if (created)
                ++entry->created;
            else
                ++entry->reused;
        }
    }

    void scope(rstd::source_location source, const char *name, RecomposeActivity activity, bool speculative) {
        auto *value = row(scopes, Site(source, name), ScopeStatistics { source, name });
        if (!value)
            return;
        switch (activity) {
        case RecomposeActivity::Visited:
            ++value->visited;
            break;
        case RecomposeActivity::Skipped:
            ++value->skipped;
            break;
        case RecomposeActivity::Evaluated:
            if (speculative)
                ++value->speculative;
            else
                ++value->executed;
            break;
        }
    }
};
}

export namespace vui::compose {
// UI-thread only. Dropping the session stops collecting without keeping the composition alive.
class StatisticsSession {
    Rc<detail::StatisticsState> state_;
    friend class Composition;
    explicit StatisticsSession(Rc<detail::StatisticsState> state) : state_(rstd::move(state)) {}

  public:
    StatisticsSession(const StatisticsSession &) = delete;
    StatisticsSession(StatisticsSession &&) = default;
    auto operator=(StatisticsSession &&) -> StatisticsSession & = default;
    auto snapshot() const -> StatisticsSnapshot {
        StatisticsSnapshot result;
        if (!state_)
            return result;
        auto scopes = state_->scopes.values();
        while (auto scope = scopes.next())
            result.scopes.push(ScopeStatistics(**scope));
        auto lazy = state_->lazy.values();
        while (auto window = lazy.next())
            result.lazy.push(LazyStatistics(**window));
        auto providers = state_->lazy_content.values();
        while (auto provider = providers.next())
            result.lazy_content.push(LazyContentStatistics(**provider));
        result.transactions = state_->transactions;
        result.omitted_sites = state_->omitted_sites;
        return result;
    }
    void reset() {
        if (!state_)
            return;
        state_.get()->scopes.clear();
        state_.get()->lazy.clear();
        state_.get()->lazy_content.clear();
        state_.get()->transactions = {};
        state_.get()->omitted_sites = 0;
    }
    void stop() {
        if (state_)
            state_.get()->active = false;
    }
};
}
