export module vui:document.tree;
import :document.memory;
import :document.layout;
import :document.text;
import :document.content;
import :document.animation;
import :document.edit;
import :document.modifier;
import :document.subcomposition;
import :layout.protocol;
import :layout.parent_data;
import :paint.protocol;
import :scene.composition;
import :motion.properties;
import :state.targets;
import :document.phase;
import :text.links;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

namespace vui {
struct DocumentIntrinsicSize {
    struct Entry {
        LayoutConstraints constraints;
        Size size;
        DocumentPadding padding;
        DocumentQueryReads reads;
    };
    Option<Entry> width, height, probe;
    auto select(MeasureMode mode) -> Option<Entry> & {
        return mode == MeasureMode::MaxWidth ? width : mode == MeasureMode::MaxHeight ? height
                                                                                      : probe;
    }
};
struct DocumentLayoutTextLinks {
    TextLinkProjection projection;
    Point origin;
    Serial source_revision;
};
struct DocumentNode {
    LayoutKind kind;
    NodeStyle style;
    Option<UiId> parent;
    ParentData parent_data;
    detail::DocumentVector<UiId> children { detail::document_allocator() };
    Size measured, desired;
    Option<LayoutConstraints> measure_constraints;
    DocumentPadding measure_padding;
    Option<detail::DocumentBox<DocumentIntrinsicSize>> intrinsic_size;
    Option<detail::DocumentBox<FlowMeasurement>> flow_measurement;
    PaintPasses paint_passes {};
    bool measure_dirty { true }, arrange_dirty { true }, subtree_arrange_dirty { true };
    bool pending_layout {}, constraint_conflict {}, subtree_reads_padding {};
    Option<Rect> arranged_slot;
    Option<detail::DocumentBox<rstd::dyn<Layout>>> layout_strategy;
    Option<BindingGuard> layout_binding;
    rstd::rc::Weak<DocumentSubcomposition> subcomposition;
    Option<detail::DocumentBox<rstd::dyn<Paint>>> painter;
    Option<BindingGuard> paint_binding;
    detail::DocumentVector<DocumentModifier> modifiers { detail::document_allocator() };
    Size modifier_content_desired, modifier_content_size;
    auto frame_size() const -> Size {
        return modifiers.is_empty() ? measured : modifiers[modifiers.len() - usize(1)].content_placement.local_size;
    }
    Transform modifier_content_transform;
    Point position;
    Transform layout_mapping;
    bool published_input_invertible { true };
    Option<Size> layout_local_size;
    Clip layout_clip;
    Transform layout_clip_transform;
    bool layout_has_text_input_area {};
    Option<Rect> layout_text_input_area;
    Option<detail::DocumentBox<DocumentLayoutTextLinks>> layout_text_links;
    bool paint_dirty { true };
    Serial repaint_mount {};
    bool premeasured {};
    Rc<DocumentPhaseObservation> phase_observations[3];
    DisplayList content;
    Option<detail::DocumentBox<RenderProperties>> frozen_paint;
    Serial mount_generation { 1 }, relation_generation { 1 };
    detail::DocumentVector<UiNodeStateSlot> states { detail::document_allocator() };
    Option<UiTreePermit> children_owner;
    Option<detail::DocumentBox<DocumentViewportLayout>> viewport;
    Option<detail::DocumentBox<DocumentTextContent>> text;
    Option<detail::DocumentBox<DocumentImageContent>> image;
    Option<detail::DocumentBox<DocumentSceneContent>> scene;
    DocumentAnimatedStyle animated;
    rstd::rc::Weak<PropertyLeaseState> property_owner[static_cast<unsigned>(PresentationProperty::Count)];
    rstd::rc::Weak<UiValueWriterState> value_writer[3];
    DocumentNode(LayoutKind value, NodeStyle properties) : kind(value), style(properties) {}
    DocumentNode(DocumentNode &&) = default;
    auto operator=(DocumentNode &&) -> DocumentNode & = default;
    ~DocumentNode() {
        while (!states.is_empty())
            (void)states.pop();
    }
};

struct DocumentSlot {
    Serial generation { 1 };
    Option<DocumentNode> node;
};
} // namespace vui
