export module vui:metadata;
import rstd;
using namespace rstd::prelude;

export namespace vui::detail {
class FrameMetadata {
    using Value = ::alloc::boxed::Box<rstd::dyn<rstd::any::Any>, rstd::alloc::SharedAllocator>;
    struct Data {
        Value value;
        bool shared {};
        Data(Value next, bool concurrent) : value(rstd::move(next)), shared(concurrent) {}
    };
    rstd::sync::Arc<Data> data_;
    explicit FrameMetadata(rstd::sync::Arc<Data> data) : data_(rstd::move(data)) {}

  public:
    auto clone() const -> FrameMetadata { return FrameMetadata(data_.clone()); }
    auto operator==(const FrameMetadata &other) const -> bool { return &*data_ == &*other.data_; }
    template <class T>
    static auto make(T value, bool concurrent_read) -> FrameMetadata {
        return make_in({}, rstd::move(value), concurrent_read);
    }
    template <class T>
    static auto make_in(rstd::alloc::SharedAllocator allocator, T value, bool concurrent_read) -> FrameMetadata {
        auto boxed = Value::make_in(allocator.clone(), rstd::move(value));
        return FrameMetadata(rstd::sync::Arc<Data>::make_in(rstd::move(allocator), rstd::move(boxed), concurrent_read));
    }
    template <class T>
    auto get() const -> const T * {
        auto value = rstd::any::downcast_ref<T>(data_->value.deref());
        return value ? value->as_raw_ptr() : nullptr;
    }
    auto concurrent_read() const -> bool { return data_->shared; }
};
}
