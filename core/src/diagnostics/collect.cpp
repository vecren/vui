module vui;
import :diagnostics.collect;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {
auto collect_label(FullCollectReason reason) -> ref<str> {
    switch (reason) {
    case FullCollectReason::NoBase:
        return "no_base"_str;
    case FullCollectReason::ViewportChanged:
        return "viewport_changed"_str;
    case FullCollectReason::LayoutDirty:
        return "layout_dirty"_str;
    case FullCollectReason::VisualFullDirty:
        return "visual_full_dirty"_str;
    case FullCollectReason::UnrecordedBase:
        return "unrecorded_base"_str;
    case FullCollectReason::InputRequest:
        return "input_request"_str;
    }
}

void FullCollectStats::record(FullCollectReason reason, bool recording) {
    switch (reason) {
    case FullCollectReason::NoBase:
        ++no_base;
        break;
    case FullCollectReason::ViewportChanged:
        ++viewport_changed;
        break;
    case FullCollectReason::LayoutDirty:
        ++layout_dirty;
        break;
    case FullCollectReason::VisualFullDirty:
        ++visual_full_dirty;
        break;
    case FullCollectReason::UnrecordedBase:
        ++unrecorded_base;
        break;
    case FullCollectReason::InputRequest:
        ++input_request;
        break;
    }
    if (!recording)
        ++input_only;
}

void UiCollectTrace::set_source(UiId id, rstd::source_location element, rstd::source_location component) {
    while (sources_.len() <= usize(id.slot))
        sources_.push(Source {});
    sources_[usize(id.slot)] = { id, element, component };
    if (pending_.node == id) {
        pending_.element = element;
        pending_.component = component;
    }
}

void UiCollectTrace::mark_dirty(Option<UiId> target, const char *operation, const char *modifier) {
    pending_ = { target ? *target : UiId {}, operation, modifier, {}, {} };
    if (target && usize(target->slot) < sources_.len()) {
        const auto &source = sources_[usize(target->slot)];
        if (source.id == *target) {
            pending_.element = source.element;
            pending_.component = source.component;
        }
    }
}

void UiCollectTrace::record(FullCollectSample sample) {
    sample.origin = rstd::exchange(pending_, LayoutDirtyOrigin {});
    if (batch_.samples.len() < usize(128))
        batch_.samples.push(rstd::move(sample));
    else
        ++batch_.dropped;
}

void UiCollectTrace::drain_into(FullCollectBatch &out) {
    out.samples.clear();
    rstd::mem::swap(out.samples, batch_.samples);
    out.dropped = rstd::exchange(batch_.dropped, Serial {});
}
} // namespace vui

namespace rstd {
auto Impl<fmt::Display, vui::FullCollectSample>::fmt(fmt::Formatter &f) const -> bool {
    const auto &e = self();
    const auto &o = e.origin;
    auto text = [](const char *s) {
        return ffi::CStr::from_ptr(s).to_str().unwrap_or("?"_str);
    };
    return f.write_fmt(fmt::Arguments::make(
        "mode={} reason={} revision={} layout={} base_revision={} base_layout={} base_recorded={} nodes={} paints={} "
        "node={}:{}:{} op={} element={}:{}:{} component={}:{}:{} modifier={}",
        e.recording ? "draw"_str : "input"_str,
        vui::collect_label(e.reason),
        e.revision,
        e.layout_revision,
        e.base_revision,
        e.base_layout_revision,
        unsigned(e.base_recorded),
        e.nodes,
        e.paints,
        o.node.session,
        o.node.slot,
        o.node.generation,
        text(o.operation),
        text(o.element.file_name()),
        o.element.line(),
        text(o.element.function_name()),
        text(o.component.file_name()),
        o.component.line(),
        text(o.component.function_name()),
        text(o.modifier)));
}

auto Impl<fmt::Display, vui::FullCollectStats>::fmt(fmt::Formatter &f) const -> bool {
    const auto &s = self();
    return f.write_fmt(fmt::Arguments::make(
        "no_base={} viewport_changed={} layout_dirty={} visual_full_dirty={} unrecorded_base={} input_request={} "
        "input_only_subset={}",
        s.no_base,
        s.viewport_changed,
        s.layout_dirty,
        s.visual_full_dirty,
        s.unrecorded_base,
        s.input_request,
        s.input_only));
}
} // namespace rstd
