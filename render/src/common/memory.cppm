module vui.render:common.memory;
import vui;

using namespace rstd::prelude;

namespace vui::gpu::detail {
template <class T>
auto frame_vector() -> MemoryVector<T> {
    return MemoryVector<T>(memory_allocator(MemoryKind::RenderFrame));
}

template <class T>
auto cache_vector() -> MemoryVector<T> {
    return MemoryVector<T>(memory_allocator(MemoryKind::RenderCache));
}

template <class K, class V, class A = rstd::alloc::SharedAllocator>
using RenderMap = rstd::collections::HashMap<K, V, rstd::hash::RandomState,
                                             ::alloc::collections::DefaultHashEqual<K>, A>;

template <class T>
using RenderTable = rstd::collections::HashTable<T, rstd::alloc::SharedAllocator>;
}
