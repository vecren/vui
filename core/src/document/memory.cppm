export module vui:document.memory;
import :memory;
import rstd;

using namespace rstd::prelude;

namespace vui::detail {
inline auto document_allocator() -> rstd::alloc::SharedAllocator {
    return memory_allocator(MemoryKind::Document);
}

template <class T>
using DocumentVector = MemoryVector<T>;

template <class T>
using DocumentBox = Box<T, rstd::alloc::SharedAllocator>;

template <class T, class... Args>
auto document_box(Args &&...args) -> DocumentBox<T> {
    return DocumentBox<T>::make_in(document_allocator(), rstd::forward<Args>(args)...);
}

template <class K, class V>
using DocumentMap = rstd::collections::HashMap<K, V, rstd::hash::RandomState,
                                               ::alloc::collections::DefaultHashEqual<K>,
                                               rstd::alloc::SharedAllocator>;

template <class K>
using DocumentSet = rstd::collections::HashSet<K, rstd::hash::RandomState,
                                               ::alloc::collections::DefaultHashEqual<K>,
                                               rstd::alloc::SharedAllocator>;
}
