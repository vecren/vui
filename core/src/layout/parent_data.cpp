module vui;
import :layout.parent_data;
using namespace rstd::prelude;
using rstd::rc::make_rc;

namespace vui {
auto ParentData::find(Serial key) const -> const Value * {
    if (entries_)
        for (const auto &entry : *entries_)
            if (entry.key == key)
                return entry.value.get();
    return nullptr;
}

auto ParentData::writable() -> Vec<Entry> & {
    if (!entries_)
        entries_ = make_rc<Vec<Entry>>();
    else if (!entries_.is_unique())
        entries_ = make_rc<Vec<Entry>>(entries_->clone());
    return *entries_.get();
}

void ParentData::set_entry(Vec<Entry> &entries, Entry value) {
    for (auto &entry : entries)
        if (entry.key == value.key) {
            entry = rstd::move(value);
            return;
        }
    entries.push(rstd::move(value));
}

void ParentData::merge(const ParentData &outer) {
    if (!outer.entries_ || entries_.get() == outer.entries_.get())
        return;
    if (!entries_) {
        entries_ = outer.entries_;
        return;
    }
    auto &entries = writable();
    for (const auto &entry : *outer.entries_)
        set_entry(entries, Entry(entry));
}

auto operator==(const ParentData &left, const ParentData &right) -> bool {
    if (left.entries_.get() == right.entries_.get())
        return true;
    if (!left.entries_ || !right.entries_ || left.entries_->len() != right.entries_->len())
        return false;
    for (const auto &entry : *left.entries_) {
        const auto *other = right.find(entry.key);
        if (!other || (entry.value.get() != other && !entry.value->equal(*other)))
            return false;
    }
    return true;
}
}
