module vui;
import :memory;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace rstd::alloc;

namespace vui {
namespace {
struct PoolBinding {
    MemoryKind owner;
    Option<ref<str>> shared_name;
};

auto pool_binding(MemoryKind kind) -> PoolBinding {
    switch (kind) {
    case MemoryKind::Document:
    case MemoryKind::Composition:
        return { MemoryKind::Document, Some("document_composition"_str) };
    case MemoryKind::Scene:
    case MemoryKind::DisplayList:
        return { MemoryKind::DisplayList, Some("scene_display_list"_str) };
    default:
        return { kind, None() };
    }
}

auto shared_kind(MemoryKind kind) -> Option<vecdraw::MemoryKind> {
    switch (kind) {
    case MemoryKind::ImageEncoded:
        return Some(vecdraw::MemoryKind::ImageEncoded);
    case MemoryKind::ImageDecode:
        return Some(vecdraw::MemoryKind::ImageDecode);
    case MemoryKind::ImagePixels:
        return Some(vecdraw::MemoryKind::ImagePixels);
    case MemoryKind::ImageUpload:
        return Some(vecdraw::MemoryKind::ImageUpload);
    case MemoryKind::ImageControl:
        return Some(vecdraw::MemoryKind::ImageControl);
    case MemoryKind::FramePlan:
        return Some(vecdraw::MemoryKind::FramePlan);
    case MemoryKind::FramePlanner:
        return Some(vecdraw::MemoryKind::FramePlanner);
    case MemoryKind::DisplayList:
        return Some(vecdraw::MemoryKind::DisplayList);
    case MemoryKind::RenderFrame:
        return Some(vecdraw::MemoryKind::RenderFrame);
    case MemoryKind::RenderCache:
        return Some(vecdraw::MemoryKind::RenderCache);
    case MemoryKind::Text:
        return Some(vecdraw::MemoryKind::Text);
    case MemoryKind::CpuRaster:
        return Some(vecdraw::MemoryKind::CpuRaster);
    case MemoryKind::VulkanHost:
        return Some(vecdraw::MemoryKind::VulkanHost);
    default:
        return None();
    }
}

auto domain(MemoryKind kind) -> const vecdraw::MemoryDomain & {
    if (const auto shared = shared_kind(kind))
        return vecdraw::memory_domain(*shared);
    if (unsigned(kind) >= unsigned(MemoryKind::Count))
        rstd::panic("invalid memory area");
#if defined(__wasm32__) && __is_target_os(unknown)
    [[clang::no_destroy]]
#endif
    static const vecdraw::MemoryDomain local[unsigned(MemoryKind::Count)];
    return local[unsigned(kind)];
}
void validate_memory_kind(MemoryKind kind) {
    if (unsigned(kind) >= unsigned(MemoryKind::Count))
        rstd::panic("invalid memory area");
}
}

auto memory_kind_name(MemoryKind kind) -> ref<str> {
    constexpr ref<str> names[] {
        "image_encoded"_str,
        "image_decode"_str,
        "image_pixels"_str,
        "image_upload"_str,
        "image_control"_str,
        "frame_plan"_str,
        "frame_planner"_str,
        "document"_str,
        "scene"_str,
        "display_list"_str,
        "composition"_str,
        "render_frame"_str,
        "render_cache"_str,
        "text"_str,
        "host"_str,
        "cpu_raster"_str,
        "localization"_str,
        "vulkan_host"_str
    };
    static_assert(sizeof(names) / sizeof(names[0]) == unsigned(MemoryKind::Count));
    validate_memory_kind(kind);
    return names[unsigned(kind)];
}

auto memory_pool_name(MemoryKind kind) -> ref<str> {
    const auto binding = pool_binding(kind);
    if (binding.shared_name)
        return *binding.shared_name;
    return memory_kind_name(binding.owner);
}

auto memory_allocator(MemoryKind kind) -> SharedAllocator {
    if (const auto shared = shared_kind(kind))
        return vecdraw::memory_allocator(*shared);
    const auto binding = pool_binding(kind);
    const bool large = binding.owner == MemoryKind::Document || binding.owner == MemoryKind::DisplayList;
    return domain(kind).allocator(domain(binding.owner), large, binding.shared_name.is_some());
}

auto memory_stats() -> MemoryStats {
    MemoryStats result;
    static_cast<vecdraw::HeapStats &>(result) = vecdraw::heap_stats();
    for (unsigned i {}; i < unsigned(MemoryKind::Count); ++i) {
        const auto owner = pool_binding(MemoryKind(i)).owner;
        auto &area = result.areas[i];
        domain(MemoryKind(i)).sample(area, result.pools[unsigned(owner)], result.pool_free_bytes, domain(owner));
        if (area.initialized)
            area.pool = owner;
    }
    return result;
}

auto memory_pool_snapshot(MemoryKind kind) -> Option<PoolSnapshot> {
    return domain(pool_binding(kind).owner).snapshot();
}

void trim_memory(MemoryKind kind) {
    domain(pool_binding(kind).owner).trim();
}
}
