export module vui:layout.parent_data;
import :types;
import :layout.types;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui {
class ParentData;

template <class T>
class ParentDataKey {
    Serial identity_ { new_session() };
    friend class ParentData;
};

struct StackChildAlignment {
    Option<Alignment> horizontal, vertical;
    auto operator==(const StackChildAlignment &) const -> bool = default;
};

inline const ParentDataKey<Scalar> row_child_weight, column_child_weight;
inline const ParentDataKey<bool> row_child_weight_fill, column_child_weight_fill;
inline const ParentDataKey<Alignment> row_child_alignment, column_child_alignment;
inline const ParentDataKey<StackChildAlignment> stack_child_alignment;
inline const ParentDataKey<bool> stack_child_match_parent;

class ParentData {
    struct Value {
        virtual ~Value() = default;
        virtual auto equal(const Value &) const -> bool = 0;
    };

    template <class T>
    struct Stored final : Value {
        T value;
        explicit Stored(T data) : value(rstd::move(data)) {}

        auto equal(const Value &other) const -> bool override {
            const auto &right = static_cast<const Stored &>(other).value;
            if constexpr (rstd::cmp::EqualityComparable<T>)
                return rstd::cmp::eq(value, right);
            else
                return false;
        }
    };

    struct Entry {
        Serial key;
        Rc<Value> value;
    };
    Rc<Vec<Entry>> entries_;

    auto find(Serial key) const -> const Value *;
    auto writable() -> Vec<Entry> &;
    static void set_entry(Vec<Entry> &, Entry value);

  public:
    template <class T>
    auto get(const ParentDataKey<T> &key) const -> const T * {
        const auto *value = find(key.identity_);
        return value ? &static_cast<const Stored<T> &>(*value).value : nullptr;
    }

    template <class T>
    void set(const ParentDataKey<T> &key, T value) {
        set_entry(writable(), { key.identity_, Rc<Value>(new Stored<T>(rstd::move(value))) });
    }

    auto has_container_options() const -> bool {
        return entries_ && (get(row_child_weight) || get(column_child_weight) || get(row_child_weight_fill) ||
                            get(column_child_weight_fill) || get(row_child_alignment) || get(column_child_alignment) ||
                            get(stack_child_alignment) || get(stack_child_match_parent));
    }
    void merge(const ParentData &outer);
    friend auto operator==(const ParentData &left, const ParentData &right) -> bool;
};
}
