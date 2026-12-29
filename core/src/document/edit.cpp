module vui;
import :document.edit;
import :layout.container;
import :document.interface;
import :document.memory;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {

auto ui_edit_operation_name(UiEditOperation operation) -> ref<str> {
    switch (operation) {
    case UiEditOperation::Handle:
        return "handle"_str;
    case UiEditOperation::Style:
        return "style"_str;
    case UiEditOperation::Text:
        return "text"_str;
    case UiEditOperation::Image:
        return "image"_str;
    case UiEditOperation::State:
        return "state"_str;
    case UiEditOperation::Children:
        return "children"_str;
    case UiEditOperation::Relation:
        return "relation"_str;
    case UiEditOperation::Capacity:
        return "capacity"_str;
    }
    return "edit"_str;
}

UiTextValue::UiTextValue(ref<str> text) : text_(String::make(text)) {}

UiTextValue::UiTextValue(const UiTextValue &other)
    : text_(other.text_.clone()), format_(other.format_), spans_(other.spans_.clone()), color(other.color) {}

auto UiTextValue::operator=(UiTextValue other) -> UiTextValue & {
    text_ = rstd::move(other.text_);
    format_ = rstd::move(other.format_);
    spans_ = rstd::move(other.spans_);
    color = other.color;
    return *this;
}

auto node_state(detail::DocumentVector<UiNodeStateSlot> &slots, NodeStateKey key) -> UiNodeState * {
    for (auto &slot : slots)
        if (slot.key == key)
            return slot.value.get();
    return nullptr;
}

void UiChildListPatch::retain(usize first, usize count) {
    if (count != usize())
        parts_.push({ first, count });
}

void UiChildListPatch::insert(UiNodeRef child) { parts_.push({ {}, {}, Some(child) }); }

auto UiEditBatch::EntryIndex::get(UiId id) const -> Option<usize> {
    auto index = entries_.get(Key { id });
    return index ? Some(usize(**index)) : None<usize>();
}

void UiEditBatch::EntryIndex::insert(UiId id, usize index) { entries_.insert({ id }, index); }

UiEditBatch::UiEditBatch(UiTreeAccess access) : entries_(detail::document_allocator()),
                                                removed_(detail::document_allocator()),
                                                recycled_(detail::document_allocator()),
                                                access_(rstd::move(access)) {}

UiEditBatch::UiEditBatch(UiEditBatch &&) = default;
auto UiEditBatch::operator=(UiEditBatch &&) -> UiEditBatch & = default;
UiEditBatch::~UiEditBatch() = default;

auto UiEditBatch::existing_id(UiNodeRef ref) const -> Option<UiId> {
    return ref.batch == owner_ && ref.index < entries_.len() ? entries_[ref.index].existing : None<UiId>();
}

void UiEditBatch::recycle_detached(UiId root, bool reuse_storage) { recycled_.push({ root, reuse_storage }); }

void UiEditBatch::style(UiNodeRef id, NodeStylePatch value) {
    if (auto target = entry(id))
        target->style = Some(rstd::move(value));
}

void UiEditBatch::style(UiNodeRef id, NodeStyle value) { style(id, NodeStylePatch::all(rstd::move(value))); }

void UiEditBatch::remove(UiId id) { removed_.push(UiId(id)); }

namespace {
auto can_reuse_native_storage(const DocumentNode &node) -> bool {
    if (node.children_owner && node.children_owner->alive())
        return false;
    if (node.layout_strategy || node.painter || node.subcomposition.upgrade())
        return false;
    switch (node.kind) {
    case LayoutKind::Leaf:
    case LayoutKind::Column:
    case LayoutKind::Row:
    case LayoutKind::Stack:
    case LayoutKind::Text:
    case LayoutKind::Image:
    case LayoutKind::Item:
        return true;
    case LayoutKind::Viewport:
    case LayoutKind::Custom:
    case LayoutKind::Scene:
        return false;
    }
    return false;
}
}

auto UiDocument::stage_text(Node &node, const UiEditBatch::Entry &entry) -> Result<StagedText, UiError> {
    const auto &value = *entry.text;
    auto format = value.format();
    if (node.kind != LayoutKind::Text || !format.valid() || !format.line_breaks.matches(value.text()) ||
        !value.color.valid())
        return Err(UiError::InvalidValue);
#if defined(__wasm32__) && __is_target_os(unknown)
    [[clang::no_destroy]]
#endif
    static const TextContent blank;
    const auto &old = node.text ? **node.text : blank;
    auto content = value.text();
    auto color = value.color;
    const UiTextSpans cleared;
    const UiTextSpans *spans = value.spans();
    if (entry.before_text.is_some()) {
        const auto &before = *entry.before_text;
        format = merge_format(text_format(old), before.format(), format);
        if (before.text() == value.text())
            content = old.value.as_str();
        if (before.color == value.color)
            color = old.color;
        if (!spans && before.spans())
            spans = &cleared;
    }
    if (!format.line_breaks.matches(content))
        format.line_breaks = {};
    if (spans && !spans->matches(content))
        return Err(UiError::InvalidValue);
    auto changed_value = old.value.as_str() != content;
    const bool changed_spans =
        spans && (old.font_spans != spans->fonts || old.colors != spans->colors ||
                  old.decorations != spans->decorations || old.inline_images != spans->inline_images);
    const bool changed_links = spans && old.links != spans->links;
    const bool full_write = entry.existing.is_none() || changed_value || changed_spans ||
                            format_changed(old, format) || old.color != color;
    if ((changed_value && value_occupied(node, UiValueProperty::Text)) ||
        (old.character_spacing != format.character_spacing &&
         property_occupied(node, PresentationProperty::CharacterSpacing)) ||
        (old.color != color && property_occupied(node, PresentationProperty::TextColor)))
        return Err(UiError::PropertyOwned);
    StagedText result;
    if (full_write || changed_links) {
        result.value = Some(TextContent {});
        auto *text = &*result.value;
        text->value = String::make(content);
        assign_format(*text, format);
        text->color = color;
        text->effects = old.effects;
        if (spans) {
            text->font_spans = spans->fonts;
            text->colors = spans->colors;
            text->decorations = spans->decorations;
            text->inline_images = spans->inline_images;
            text->links = spans->links;
        } else if (!changed_value) {
            text->colors = TextColors(old.colors);
            text->decorations = TextDecorations(old.decorations);
            text->inline_images = TextInlineImages(old.inline_images);
            text->font_spans = TextFontSpans(old.font_spans);
            text->links = old.links;
        }
        text->source_revision = old.source_revision + Serial(changed_value);
        text->links_revision = old.links_revision;
        if (old.links != text->links)
            text->advance_links_revision();
        if (!changed_value)
            text->boundaries = TextBoundaries(old.boundaries);
        if (!full_write) {
            text->width = old.width;
            text->height = old.height;
            if (old.layout)
                text->layout = Some(TextLayout(*old.layout));
            text->error = old.error;
            text->dirty = old.dirty;
            if (!text->dirty && text->layout) {
                auto projection = text->links.project(*text->layout);
                if (projection.is_err())
                    return Err(UiError::TextLayoutFailed);
                text->link_projection = rstd::move(projection).unwrap();
            }
            result.links_only = true;
        }
    }
    return Ok(rstd::move(result));
}

auto UiDocument::stage_image(Node &node, const UiEditBatch::Entry &entry) -> Result<Option<ImageContent>, UiError> {
    const auto &source = *entry.image;
    UiImageValue value { source.data ? Some(ImageData(*source.data)) : None<ImageData>(),
                         source.fit,
                         source.sampling,
                         source.tint,
                         source.radial,
                         source.resident };
    if (node.kind != LayoutKind::Image || !value.tint.valid() || !value.radial.valid() ||
        unsigned(value.fit) > unsigned(ImageFit::Cover) ||
        unsigned(value.sampling) > unsigned(ImageSampling::Linear) ||
        (value.resident && (value.data || !value.resident->valid())))
        return Err(UiError::InvalidValue);
    static const ImageContent blank;
    const auto &old = node.image ? **node.image : blank;
    if (entry.before_image.is_some()) {
        const auto &before = *entry.before_image;
        if (before.data == value.data && before.resident == value.resident) {
            value.data = old.data.is_some() ? Some(ImageData(*old.data)) : None<ImageData>();
            value.resident = old.resident;
        }
        if (before.fit == value.fit)
            value.fit = old.fit;
        if (before.sampling == value.sampling)
            value.sampling = old.sampling;
        if (before.tint == value.tint)
            value.tint = old.tint;
        if (before.radial == value.radial)
            value.radial = old.radial;
    }
    const bool same_image = old.data == value.data && old.resident == value.resident;
    if (!same_image && value_occupied(node, UiValueProperty::Image))
        return Err(UiError::PropertyOwned);
    if (entry.existing && same_image && old.fit == value.fit && old.sampling == value.sampling &&
        old.tint == value.tint && old.radial == value.radial)
        return Ok(None<ImageContent>());
    ImageContent image;
    image.data = rstd::move(value.data);
    image.resident = value.resident;
    image.fit = value.fit;
    image.sampling = value.sampling;
    image.tint = value.tint;
    image.radial = value.radial;
    return Ok(Some(rstd::move(image)));
}

auto UiDocument::node_kind(const UiEditBatch &edit, UiNodeRef ref) -> Result<LayoutKind, UiError> {
    if (ref.batch != edit.owner_ || ref.index >= edit.entries_.len())
        return Err(UiError::InvalidId);
    const auto &entry = edit.entries_[ref.index];
    if (entry.existing.is_none())
        return Ok(entry.kind);
    auto node = resolve(*entry.existing);
    return node ? Result<LayoutKind, UiError>(Ok(node->kind)) : Result<LayoutKind, UiError>(Err(UiError::InvalidId));
}

auto UiDocument::inspect_child_patch(const UiChildListPatch &patch, slice<UiId> old,
                                     detail::DocumentVector<u8> &kept) -> Result<usize, UiError> {
    kept.resize(old.len(), u8 {});
    usize size {};
    for (const auto &part : patch.parts_) {
        const auto count = part.inserted ? usize(1) : part.count;
        if (count > usize::MAX - size)
            return Err(UiError::Limit);
        size += count;
        if (part.inserted)
            continue;
        if (part.first > old.len() || count > old.len() - part.first)
            return Err(UiError::InvalidValue);
        for (auto index = part.first; index < part.first + count; ++index) {
            if (kept[index] != u8())
                return Err(UiError::InvalidValue);
            kept[index] = u8(1);
        }
    }
    return Ok(size);
}

auto UiDocument::stage_measure_view(const UiEditBatch &edit, UiNodeRef root, EditMeasureView &view)
    -> Result<empty, UiError> {
    if (edit.error_)
        return Err(*edit.error_);
    if (!edit.access_.valid(session_))
        return Err(UiError::PropertyOwned);
    const auto identify = [&](UiNodeRef ref) -> Result<UiId, UiError> {
        if (ref.batch != edit.owner_ || ref.index >= edit.entries_.len())
            return Err(UiError::InvalidId);
        const auto &entry = edit.entries_[ref.index];
        if (entry.existing) {
            if (!resolve(*entry.existing))
                return Err(UiError::InvalidId);
            return Ok(UiId(*entry.existing));
        }
        if (ref.index >= usize(1'000'000))
            return Err(UiError::Limit);
        return Ok(UiId { edit.owner_, Index(ref.index.to_primitive()), 1 });
    };
    const auto removed = [&](UiId id) {
        for (auto retired : edit.removed_)
            if (id == retired)
                return true;
        return false;
    };
    const auto excluded = [&](UiId id) {
        for (auto recycled : edit.recycled_) {
            auto contained = is_descendant(recycled.root, id);
            if (contained.is_ok() && contained.unwrap())
                return true;
        }
        if (!edit.removed_.is_empty())
            for (auto ancestor = resolve(id); ancestor && ancestor->parent; ancestor = resolve(*ancestor->parent))
                if (removed(*ancestor->parent))
                    return true;
        return removed(id);
    };
    auto root_id = identify(root);
    if (root_id.is_err())
        return Err(root_id.unwrap_err());
    view.root = root_id.unwrap();
    const auto stage = [&](const auto &self, UiId id, Option<UiId> parent, bool parent_mount_unchanged, Index depth)
        -> Result<empty, UiError> {
        if (depth == 256 || view.entries.len() >= usize(1'000'000))
            return Err(UiError::Limit);
        if (view.indices.get(id))
            return Err(UiError::InvalidValue);
        const auto index = id.session == edit.owner_ ? Some(usize(id.slot)) : edit.indices_.get(id);
        const auto *entry = index ? &edit.entries_[*index] : nullptr;
        auto *node = resolve(id);
        if ((!node && (!entry || entry->existing)) || (node && excluded(id)))
            return Err(UiError::InvalidId);
        const auto kind = node ? node->kind : entry->kind;
        if (kind == LayoutKind::Viewport || kind == LayoutKind::Custom || kind == LayoutKind::Scene ||
            unsigned(kind) > unsigned(LayoutKind::Item) || (entry && entry->layout) ||
            (node && node->layout_strategy))
            return Err(UiError::InvalidValue);
        const auto slot = view.entries.len();
        view.indices.insert(id, slot);
        view.entries.push(EditMeasureView::Entry { kind, {} });
        EditMeasureView::Entry staged { kind, node ? node->style : NodeStyle {} };
        if (entry && entry->layout_modifiers)
            staged.modifiers = &*entry->layout_modifiers;
        if (entry && entry->parent_data)
            staged.parent_data = &*entry->parent_data;
        staged.mount_unchanged = node && (!parent || (parent_mount_unchanged && node->parent == parent));
        Option<Node> fresh;
        if (entry && !node)
            fresh = Some(Node(kind, {}));
        auto *base = node ? node : entry ? &*fresh
                                         : nullptr;
        if (entry && entry->style) {
            auto checked = validate_style(*base, *entry->style);
            if (checked.is_err())
                return Err(checked.unwrap_err());
            staged.style = checked.unwrap();
        }
        const auto cached = !node && edit.measured_content_ ? (*edit.measured_content_)->get(*index)
                                                            : None<ref<UiEditBatch::FreshContent>>();
        if (cached) {
            const auto &content = **cached;
            staged.fresh_text = content.text ? &**content.text : nullptr;
            staged.fresh_image = content.image ? &**content.image : nullptr;
        } else if (entry && entry->text) {
            auto text = stage_text(*base, *entry);
            if (text.is_err())
                return Err(text.unwrap_err());
            auto content = text.unwrap();
            if (!content.links_only && content.value)
                staged.text = Some(detail::document_box<TextContent>(rstd::move(*content.value)));
        }
        if (!cached && entry && entry->image) {
            auto image = stage_image(*base, *entry);
            if (image.is_err())
                return Err(image.unwrap_err());
            if (auto content = image.unwrap())
                staged.image = Some(detail::document_box<ImageContent>(rstd::move(*content)));
        }
        if (!node && (staged.text || staged.image)) {
            // New content has no live property owner or merge base to revalidate.
            if (!edit.measured_content_)
                edit.measured_content_ = Some(detail::document_box<UiEditBatch::FreshContentMap>(
                    UiEditBatch::FreshContentMap::make_in(detail::document_allocator())));
            staged.fresh_text = staged.text ? &**staged.text : nullptr;
            staged.fresh_image = staged.image ? &**staged.image : nullptr;
            (*edit.measured_content_)->insert(*index, UiEditBatch::FreshContent { staged.text.take(), staged.image.take() });
        }
        if (!node && kind == LayoutKind::Text && !staged.text && !staged.fresh_text)
            staged.text = Some(detail::document_box<TextContent>());
        if (!node && kind == LayoutKind::Image && !staged.image && !staged.fresh_image)
            staged.image = Some(detail::document_box<ImageContent>());

        const auto old = node ? node->children.as_slice() : slice<UiId> {};
        const auto append = [&](UiNodeRef ref) -> Option<UiError> {
            auto identified = identify(ref);
            if (identified.is_err())
                return Some(identified.unwrap_err());
            const auto child = identified.unwrap();
            if (auto *live = resolve(child); live && live->parent != Some(id)) {
                if (root_ == Some(child))
                    return Some(UiError::Root);
                auto allowed = relation_access(child, edit.access_);
                if (allowed.is_err())
                    return Some(allowed.unwrap_err());
            }
            staged.children.push(UiId(child));
            return None();
        };
        if (entry && (entry->children || entry->child_patch) && node) {
            auto allowed = children_access(id, edit.access_);
            if (allowed.is_err())
                return Err(allowed.unwrap_err());
        }
        if (entry && entry->children) {
            for (auto ref : *entry->children)
                if (auto error = append(ref))
                    return Err(*error);
        } else if (entry && entry->child_patch) {
            const auto &patch = (**entry->child_patch).request;
            detail::DocumentVector<u8> kept { detail::document_allocator() };
            auto inspected = inspect_child_patch(patch, old, kept);
            if (inspected.is_err())
                return Err(inspected.unwrap_err());
            staged.children.reserve(inspected.unwrap());
            for (const auto &part : patch.parts_) {
                if (part.inserted) {
                    if (auto error = append(*part.inserted))
                        return Err(*error);
                } else
                    staged.children.extend_from_slice(old.subslice(part.first, part.count));
            }
        } else {
            for (auto child : old)
                if (!removed(child))
                    staged.children.push(UiId(child));
        }
        if (!staged.children.is_empty()) {
            if (!accepts_children(kind))
                return Err(UiError::MissingChild);
            if (kind == LayoutKind::Item)
                return Err(UiError::InvalidValue);
        }
        for (auto child : staged.children) {
            auto child_staged = self(self, child, Some(UiId(id)), staged.mount_unchanged, depth + 1);
            if (child_staged.is_err())
                return Err(child_staged.unwrap_err());
        }
        view.entries[slot] = rstd::move(staged);
        return Ok(empty {});
    };
    return stage(stage, view.root, None(), true, 0);
}

auto UiDocument::prepare(UiEditBatch edit) -> Result<PreparedEdit, UiEditError> {
    Option<UiNodeRef> active_ref;
    auto operation = UiEditOperation::Handle;
    auto fail = [&](UiError error) -> Result<PreparedEdit, UiEditError> {
        return Err(UiEditError { error, active_ref, operation });
    };
    if (!can_route())
        return fail(UiError::Routing);
    if (edit.error_.is_some())
        return fail(*edit.error_);
    if (!edit.access_.valid(session_))
        return fail(UiError::PropertyOwned);
    PreparedEdit result;
    result.batch_ = edit.owner_;
    result.document_ = this;
    result.session_ = session_;
    result.base_ = revision_;
    result.lifetime_ = lifetime();
    struct Recyclable {
        UiId id;
        bool reuse_storage;
    };
    detail::DocumentVector<Recyclable> recyclable { detail::document_allocator() };
    for (const auto &request : edit.recycled_) {
        const auto root = request.root;
        auto node = resolve(root);
        if (!node || node->parent || root_ == Some(root))
            return fail(UiError::InvalidId);
        auto allowed = children_access(root, edit.access_);
        if (allowed.is_err())
            return fail(allowed.unwrap_err());
        for (auto previous : result.recycled_)
            if (previous == root)
                return fail(UiError::InvalidValue);
        result.recycled_.push(UiId(root));
        const auto first = recyclable.len();
        recyclable.push({ root, request.reuse_storage && can_reuse_native_storage(*node) });
        for (auto i = first; i < recyclable.len(); ++i) {
            const auto candidate = recyclable[i];
            const auto &current = *resolve(candidate.id);
            for (auto child : current.children) {
                const bool reuse = candidate.reuse_storage && can_reuse_native_storage(*resolve(child));
                recyclable.push({ child, reuse });
            }
        }
    }
    for (auto id : edit.removed_) {
        if (!valid(id))
            return fail(UiError::InvalidId);
        if (root_ == Some(id))
            return fail(UiError::Root);
        for (auto recycled : result.recycled_)
            if (is_descendant(recycled, id).unwrap())
                return fail(UiError::InvalidValue);
        auto allowed = relation_access(id, edit.access_);
        if (allowed.is_err())
            return fail(allowed.unwrap_err());
        for (auto previous : result.retired_) {
            if (is_descendant(previous, id).unwrap() || is_descendant(id, previous).unwrap())
                return fail(UiError::InvalidValue);
        }
        result.retired_.push(UiId(id));
        if (resolve(id)->parent.is_some())
            edit.existing(*resolve(id)->parent);
    }
    for (usize i {}; i < edit.entries_.len(); ++i) {
        auto existing = edit.entries_[i].existing;
        const auto *node = existing ? resolve(*existing) : nullptr;
        if (existing && !node)
            return fail(UiError::InvalidId);
        if (existing) {
            for (auto recycled : result.recycled_)
                if (is_descendant(recycled, *existing).unwrap())
                    return fail(UiError::InvalidValue);
            for (auto removed : result.retired_)
                if (is_descendant(removed, *existing).unwrap())
                    return fail(UiError::InvalidValue);
        }
        if (auto &patch = edit.entries_[i].child_patch; patch) {
            active_ref = Some(UiNodeRef { edit.owner_, i });
            operation = UiEditOperation::Children;
            auto &plan = **patch;
            const auto old = node ? node->children.as_slice() : slice<UiId> {};
            detail::DocumentVector<u8> kept { detail::document_allocator() };
            auto inspected = inspect_child_patch(plan.request, old, kept);
            if (inspected.is_err())
                return fail(inspected.unwrap_err());
            plan.size = inspected.unwrap();
            for (usize index {}; index < old.len(); ++index) {
                const auto child = old[index];
                bool retired {};
                for (auto removed : result.retired_)
                    retired |= removed == child;
                if (kept[index] != u8()) {
                    if (retired)
                        return fail(UiError::InvalidValue);
                } else if (!retired) {
                    plan.detached.push(UiId(child));
                    edit.existing(child);
                }
            }
            active_ref = None();
            operation = UiEditOperation::Handle;
        } else if (node && edit.entries_[i].children)
            for (auto child : node->children) {
                bool retired {};
                for (auto removed : result.retired_)
                    retired |= is_descendant(removed, child).unwrap();
                if (!retired)
                    edit.existing(child);
            }
        if (node && node->parent.is_some())
            edit.existing(*node->parent);
    }
    result.indices_ = rstd::move(edit.indices_);
    usize next_slot {};
    usize entry_index {};
    Option<Node> vacant;
    for (auto &entry : edit.entries_) {
        active_ref = Some(UiNodeRef { edit.owner_, entry_index++ });
        operation = UiEditOperation::Handle;
        typename PreparedEdit::Entry prepared;
        if (entry.existing.is_some()) {
            prepared.id = *entry.existing;
            auto node = resolve(prepared.id);
            entry.kind = node->kind;
            prepared.parent = node->parent;
            if (!entry.child_patch)
                for (auto child : node->children)
                    prepared.children.push(UiId(child));
        } else {
            for (usize i {}; i < recyclable.len(); ++i) {
                const auto candidate = recyclable[i];
                const auto id = candidate.id;
                if (id.generation >= ~Serial {} - 1 || resolve(id)->kind != entry.kind)
                    continue;
                prepared.id = { session_, id.slot, id.generation + 1 };
                prepared.reuse_storage = candidate.reuse_storage && !entry.layout && !entry.children_owner;
                if (prepared.reuse_storage)
                    ++result.reuse_count_;
                recyclable.remove(i);
                break;
            }
            if (!prepared.id.valid()) {
                while (next_slot < slots_.len() &&
                       (slots_[next_slot].node.is_some() || slots_[next_slot].generation == ~Serial {}))
                    ++next_slot;
                if (next_slot >= usize(1'000'000))
                    return fail(UiError::Limit);
                prepared.id = { session_, Index(next_slot.to_primitive()), next_slot < slots_.len() ? slots_[next_slot].generation : 1 };
                ++next_slot;
            }
            if (unsigned(entry.kind) > unsigned(LayoutKind::Item))
                return fail(UiError::InvalidValue);
            if (prepared.reuse_storage) {
                if (!vacant)
                    vacant = Some(Node(entry.kind, NodeStyle {}));
                vacant->kind = entry.kind;
            } else {
                prepared.fresh = Some(Node(entry.kind, NodeStyle {}));
                if (entry.kind == LayoutKind::Viewport)
                    prepared.fresh->viewport = Some(detail::document_box<ViewportLayout>());
                if (entry.kind == LayoutKind::Text)
                    prepared.fresh->text = Some(detail::document_box<TextContent>());
                if (entry.kind == LayoutKind::Image)
                    prepared.fresh->image = Some(detail::document_box<ImageContent>());
                if (entry.kind == LayoutKind::Scene)
                    prepared.fresh->scene = Some(detail::document_box<SceneContent>());
            }
        }
        auto node = entry.existing ? resolve(prepared.id) : prepared.reuse_storage ? &*vacant
                                                                                   : &*prepared.fresh;
        if (entry.parent_data) {
            prepared.parent_data_declared = true;
            operation = UiEditOperation::State;
            auto reading = acquire_read();
            if (reading.is_err())
                return fail(reading.unwrap_err());
            auto guard = reading.unwrap();
            if (*entry.parent_data != node->parent_data)
                prepared.parent_data = rstd::move(entry.parent_data);
        }
        if (entry.layout) {
            prepared.layout = rstd::move(entry.layout);
            prepared.layout_changed = true;
        }
        if (entry.style.is_some()) {
            operation = UiEditOperation::Style;
            auto checked = validate_style(*node, *entry.style);
            if (checked.is_err())
                return fail(checked.unwrap_err());
            auto style = checked.unwrap();
            auto &old = node->style;
            if (entry.existing.is_none() || old != style)
                prepared.style = Some(style);
        }
        for (auto &state : entry.states) {
            operation = UiEditOperation::State;
            if (node_state(node->states, state.key))
                return fail(UiError::InvalidValue);
            prepared.states.push(rstd::move(state));
        }
        for (auto &patch : entry.patches) {
            operation = UiEditOperation::State;
            auto state = node_state(prepared.states, patch.key);
            if (!state)
                state = node_state(node->states, patch.key);
            if (!state || state->type() != patch.value->type())
                return fail(UiError::InvalidValue);
            prepared.patches.push(rstd::move(patch));
        }
        for (const auto &state : node->states)
            prepared.state_types.push({ state.key, state.value->type() });
        for (const auto &state : prepared.states)
            prepared.state_types.push({ state.key, state.value->type() });
        if (entry.children_owner.is_some()) {
            operation = UiEditOperation::Children;
            auto permit = *entry.children_owner;
            if (!accepts_children(node->kind) || !permit.alive() || permit.document() != session_)
                return fail(UiError::PropertyOwned);
            if (node->children_owner.is_some() && node->children_owner->alive() &&
                !permit.same_owner(*node->children_owner))
                return fail(UiError::PropertyOwned);
            if (node->children_owner.is_none() || !permit.same_owner(*node->children_owner))
                prepared.children_owner = Some(rstd::move(permit));
        }
        auto cached = edit.measured_content_ && !entry.existing
                          ? (*edit.measured_content_)->remove(active_ref->index)
                          : None<UiEditBatch::FreshContent>();
        if (cached && cached->text) {
            if (prepared.reuse_storage) {
                prepared.rebound_content = Some(result.rebound_text_.len());
                result.rebound_text_.push(rstd::move(**cached->text));
            } else
                prepared.text = rstd::move(cached->text);
        } else if (entry.text) {
            operation = UiEditOperation::Text;
            auto staged = stage_text(*node, entry);
            if (staged.is_err())
                return fail(staged.unwrap_err());
            auto text = staged.unwrap();
            prepared.text_links_only = text.links_only;
            if (text.value) {
                if (prepared.reuse_storage) {
                    prepared.rebound_content = Some(result.rebound_text_.len());
                    result.rebound_text_.push(rstd::move(*text.value));
                } else
                    prepared.text = Some(detail::document_box<TextContent>(rstd::move(*text.value)));
            }
        }
        if (cached && cached->image) {
            if (prepared.reuse_storage) {
                prepared.rebound_content = Some(result.rebound_image_.len());
                result.rebound_image_.push(rstd::move(**cached->image));
            } else
                prepared.image = rstd::move(cached->image);
        } else if (entry.image) {
            operation = UiEditOperation::Image;
            auto staged = stage_image(*node, entry);
            if (staged.is_err())
                return fail(staged.unwrap_err());
            auto image = staged.unwrap();
            if (image) {
                if (prepared.reuse_storage) {
                    prepared.rebound_content = Some(result.rebound_image_.len());
                    result.rebound_image_.push(rstd::move(*image));
                } else
                    prepared.image = Some(detail::document_box<ImageContent>(rstd::move(*image)));
            }
        }
        if (prepared.reuse_storage && !prepared.rebound_content) {
            if (entry.kind == LayoutKind::Text) {
                prepared.rebound_content = Some(result.rebound_text_.len());
                result.rebound_text_.push(TextContent {});
            } else if (entry.kind == LayoutKind::Image) {
                prepared.rebound_content = Some(result.rebound_image_.len());
                result.rebound_image_.push(ImageContent {});
            }
        }
        prepared.kind = entry.kind;
        prepared.created = entry.existing.is_none();
        prepared.preserve_mount = entry.preserve_mount;
        if (prepared.created)
            result.indices_.insert(prepared.id, result.entries_.len());
        result.entries_.push(rstd::move(prepared));
    }
    for (usize i {}; i < edit.entries_.len(); ++i) {
        active_ref = Some(UiNodeRef { edit.owner_, i });
        operation = UiEditOperation::Children;
        auto &source = edit.entries_[i];
        auto &entry = result.entries_[i];
        if (!source.children && !source.child_patch)
            continue;
        if (source.existing.is_some()) {
            auto allowed = children_access(entry.id, edit.access_);
            if (allowed.is_err())
                return fail(allowed.unwrap_err());
        }
        if (source.children_owner.is_some() && !edit.access_.allows(*source.children_owner))
            return fail(UiError::PropertyOwned);
        const auto size = source.child_patch ? (**source.child_patch).size : source.children->len();
        if ((source.kind == LayoutKind::Leaf || source.kind == LayoutKind::Text || source.kind == LayoutKind::Image ||
             source.kind == LayoutKind::Scene) &&
            size != usize())
            return fail(UiError::MissingChild);
        if (source.kind == LayoutKind::Viewport && size > usize(1))
            return fail(UiError::InvalidValue);
        const auto detached = source.child_patch ? (**source.child_patch).detached.as_slice()
                                                 : entry.children.as_slice();
        for (auto child : detached)
            if (auto previous = result.lookup(child))
                previous->parent = None();
        entry.children.clear();
        if (source.child_patch)
            entry.children.reserve(size);
    }
    for (usize i {}; i < edit.entries_.len(); ++i) {
        active_ref = Some(UiNodeRef { edit.owner_, i });
        operation = UiEditOperation::Children;
        auto &source = edit.entries_[i];
        auto &entry = result.entries_[i];
        if (!source.children && !source.child_patch)
            continue;
        const auto attach = [&](UiNodeRef ref) -> Option<UiError> {
            if (ref.batch != edit.owner_ || ref.index >= result.entries_.len())
                return Some(UiError::InvalidId);
            auto &child = result.entries_[ref.index];
            if (!child.created && child.parent != Some(entry.id)) {
                auto allowed = relation_access(child.id, edit.access_);
                if (allowed.is_err())
                    return Some(allowed.unwrap_err());
            }
            if (root_ == Some(child.id))
                return Some(UiError::Root);
            if (child.parent.is_some()) {
                if (*child.parent == entry.id)
                    return Some(UiError::InvalidValue);
                auto parent_index = result.indices_.get(*child.parent);
                if (!parent_index || edit.entries_[*parent_index].children || edit.entries_[*parent_index].child_patch)
                    return Some(UiError::InvalidValue);
            }
            child.parent = Some(entry.id);
            entry.children.push(UiId(child.id));
            return None();
        };
        if (source.child_patch) {
            const auto *node = source.existing ? resolve(*source.existing) : nullptr;
            const auto old = node ? node->children.as_slice() : slice<UiId> {};
            for (const auto &part : (**source.child_patch).request.parts_) {
                if (part.inserted) {
                    if (auto error = attach(*part.inserted))
                        return fail(*error);
                } else {
                    entry.children.extend_from_slice(old.subslice(part.first, part.count));
                }
            }
        } else {
            for (auto ref : *source.children)
                if (auto error = attach(ref))
                    return fail(*error);
        }
    }
    for (auto removed : result.retired_) {
        auto parent = resolve(removed)->parent;
        if (parent.is_some())
            result.lookup(*parent)->children.retain([&](UiId id) {
                return id != removed;
            });
    }
    for (usize i {}; i < result.entries_.len(); ++i) {
        auto &entry = result.entries_[i];
        if (!edit.entries_[i].child_patch)
            entry.children.retain([&](UiId id) {
                auto child = result.lookup(id);
                return !child || child->parent == Some(entry.id);
            });
        if (auto old = resolve(entry.id)) {
            entry.relation_changed = old->parent != entry.parent;
            if (entry.relation_changed && !entry.parent_data && !edit.entries_[i].parent_data)
                entry.parent_data = Some(ParentData {});
            entry.children_changed = old->children.len() != entry.children.len();
            for (usize child {}; !entry.children_changed && child < entry.children.len(); ++child)
                entry.children_changed = old->children[child] != entry.children[child];
        } else {
            entry.relation_changed = entry.parent.is_some();
            entry.children_changed = !entry.children.is_empty();
        }
    }
    result.slots_ = next_slot > slots_.len() ? next_slot : slots_.len();

    enum class Visit : unsigned char {
        Unseen,
        Visiting,
        Verified,
    };
    enum class MountBoundary : unsigned char {
        None,
        Preserved,
        Remount,
    };
    struct RelationPath {
        Visit visit {};
        MountBoundary boundary {};
        bool connected {};
    };
    detail::DocumentVector<RelationPath> paths { detail::document_allocator() };
    detail::DocumentVector<usize> pending { detail::document_allocator() };
    auto check_path = [&](usize origin) -> Option<UiError> {
        if (paths.is_empty()) {
            paths.reserve(result.entries_.len());
            for (usize i {}; i < result.entries_.len(); ++i)
                paths.push(RelationPath {});
        }
        RelationPath resolved;
        auto cursor = origin;
        for (;;) {
            auto &path = paths[cursor];
            if (path.visit == Visit::Verified) {
                resolved = path;
                break;
            }
            if (path.visit == Visit::Visiting)
                return Some(UiError::Cycle);
            path.visit = Visit::Visiting;
            pending.push(usize(cursor));
            const auto &entry = result.entries_[cursor];
            if (!entry.parent) {
                resolved.connected = root_ == Some(entry.id);
                break;
            }
            // Staging includes committed ancestors and excludes retired subtrees.
            auto parent = result.indices_.get(*entry.parent);
            if (!parent)
                return Some(UiError::InvalidId);
            cursor = *parent;
        }
        resolved.visit = Visit::Verified;
        while (auto index = pending.pop()) {
            auto &entry = result.entries_[*index];
            const bool changed_mount = entry.relation_changed && !entry.created && !entry.preserve_mount;
            entry.remount_required = changed_mount && resolved.boundary != MountBoundary::Remount;
            if (entry.preserve_mount)
                resolved.boundary = MountBoundary::Preserved;
            else if (changed_mount)
                resolved.boundary = MountBoundary::Remount;
            paths[*index] = resolved;
        }
        return None();
    };
    operation = UiEditOperation::Relation;
    for (usize i {}; i < result.entries_.len(); ++i) {
        auto &entry = result.entries_[i];
        // A cycle must contain a new parent edge. Walk unchanged edges only when reached from one.
        if (entry.relation_changed) {
            if (!entry.parent)
                entry.remount_required = !entry.created && !entry.preserve_mount;
            else if (auto error = check_path(i)) {
                active_ref = Some(UiNodeRef { edit.owner_, i });
                return fail(*error);
            }
        }
        if (!entry.reuse_storage) {
            auto node = entry.fresh.is_some() ? &*entry.fresh : resolve(entry.id);
            node->states.reserve(entry.states.len());
        }
    }
    for (usize i {}; i < edit.entries_.len(); ++i) {
        if (!edit.entries_[i].preserve_mount)
            continue;
        active_ref = Some(UiNodeRef { edit.owner_, i });
        operation = UiEditOperation::Relation;
        auto &entry = result.entries_[i];
        if (entry.created || !mounted(entry.id))
            return fail(UiError::InvalidValue);
        auto allowed = relation_access(entry.id, edit.access_);
        if (allowed.is_err())
            return fail(allowed.unwrap_err());
        if (auto error = check_path(i))
            return fail(*error);
        if (!paths[i].connected)
            return fail(UiError::InvalidValue);
        result.preserved_.push(UiId(entry.id));
    }
    slots_.reserve(result.slots_ - slots_.len());
    input_changes_.reserve(result.entries_.len() + result.retired_.len());
    animation_completions_.reserve(animations_.len());
    result.retirement_ = Some(Box<typename PreparedEdit::Retirement>::make());
    result.access_ = rstd::move(edit.access_);
    return Ok(rstd::move(result));
}

auto UiDocument::publish(PreparedEdit edit) -> Result<UiCommitReport, UiError> {
    if (!can_route())
        return Err(UiError::Routing);
    if (!edit.lifetime_.alive() || edit.session_ != session_ || edit.base_ != revision_)
        return Err(UiError::StaleBase);
    if (!edit.access_.valid(session_))
        return Err(UiError::PropertyOwned);
    for (const auto &entry : edit.entries_)
        if (entry.children_owner.is_some() && !entry.children_owner->alive())
            return Err(UiError::PropertyOwned);
    editing_ = true;
    struct Guard {
        bool &value;
        ~Guard() { value = false; }
    } guard { editing_ };
    UiCommitReport report;
    while (slots_.len() < edit.slots_)
        slots_.push(Slot {});
    for (auto root : edit.recycled_) {
        erase(root, edit.reuse_count_ != usize() ? &edit : nullptr);
        changed(false, Some(root));
    }
    for (auto &entry : edit.entries_)
        if (entry.reuse_storage) {
            slots_[usize(entry.id.slot)].generation = entry.id.generation;
            ++report.native_reused;
            ++report.created;
        } else if (entry.fresh.is_some()) {
            slots_[usize(entry.id.slot)].node = rstd::move(entry.fresh);
            ++report.created;
        }
    for (auto &entry : edit.entries_) {
        if (!entry.layout || entry.created)
            continue;
        auto &node = *resolve(entry.id);
        if (!node.layout_strategy || node.layout_strategy->as_ref().concrete_type_id() != entry.layout->as_ref().concrete_type_id())
            reset_layout_relations(node, &edit);
    }
    for (auto &entry : edit.entries_) {
        auto node = resolve(entry.id);
        entry.updated = entry.style.is_some() || entry.text.is_some() || entry.image.is_some() ||
                        entry.parent_data.is_some() || !entry.states.is_empty() || !entry.patches.is_empty() ||
                        entry.children_owner.is_some() || entry.axes.is_some() || entry.layout.is_some() ||
                        entry.children_changed || entry.relation_changed;
        if (entry.layout) {
            if (node->layout_binding)
                node->layout_binding->disconnect();
            entry.previous_layout_binding = rstd::exchange(node->layout_binding, None<BindingGuard>());
            entry.layout = rstd::exchange(node->layout_strategy, rstd::move(entry.layout));
        }
        if (entry.style.is_some()) {
            entry.previous_style = Some(node->style);
            node->style = *entry.style;
        }
        if (entry.text.is_some()) {
            auto previous = rstd::move(node->text);
            node->text = rstd::move(entry.text);
            entry.text = rstd::move(previous);
            node->paint_dirty |= !entry.text_links_only;
        }
        if (entry.image.is_some()) {
            auto previous = rstd::move(node->image);
            node->image = rstd::move(entry.image);
            entry.image = rstd::move(previous);
            node->paint_dirty = true;
        }
        if (entry.reuse_storage && node->states.capacity() < entry.states.len()) {
            node->states = rstd::move(entry.states);
        } else {
            for (auto &state : entry.states)
                node->states.push(rstd::move(state));
        }
        for (auto &patch : entry.patches)
            patch.value->publish(*node_state(node->states, patch.key));
        if (entry.parent_data)
            rstd::swap(node->parent_data, *entry.parent_data);
        if (entry.children_owner.is_some())
            node->children_owner = Some(UiTreePermit(*entry.children_owner));
        if (entry.axes.is_some())
            (*node->viewport)->axes = *entry.axes;
        if (entry.viewport_layout.is_some())
            (*node->viewport)->options = *entry.viewport_layout;
        if (entry.relation_changed) {
            entry.premeasured = !entry.created && node->premeasured;
            ++node->relation_generation;
            node->parent = entry.parent;
            invalidate_input_eligibility(entry.id);
        }
        if (entry.children_changed) {
            if (entry.reuse_storage && node->children.capacity() >= entry.children.len())
                node->children.extend_from_slice(entry.children.as_slice());
            else
                node->children = rstd::move(entry.children);
            invalidate_children(entry.id);
        }
    }
    for (auto id : edit.retired_) {
        auto node = resolve(id);
        node->parent = None();
        node->parent_data = {};
        remount(id);
        ++node->relation_generation;
        invalidate_input_eligibility(id);
    }
    for (auto &entry : edit.entries_) {
        const bool measured = entry.premeasured;
        if (entry.remount_required)
            remount(entry.id, edit.preserved_.as_slice());
        if (entry.previous_style.is_some())
            style_changed(entry.id, *resolve(entry.id), *entry.previous_style);
        if (entry.created || !entry.states.is_empty() || !entry.patches.is_empty() || entry.children_owner.is_some() ||
            (entry.text.is_some() && !entry.text_links_only) || entry.image.is_some() || entry.axes.is_some() ||
            entry.layout_changed || entry.children_changed || (entry.relation_changed && !measured))
            changed(true, Some(entry.id), !collect_trace_ || layout_dirty_ ? "publish" : entry.created                      ? "publish.create"
                                                                                     : entry.children_changed               ? "publish.children"
                                                                                     : entry.layout_changed                 ? "publish.layout"
                                                                                     : entry.relation_changed               ? "publish.relation"
                                                                                     : !entry.patches.is_empty()            ? "publish.patch"
                                                                                     : !entry.states.is_empty()             ? "publish.state"
                                                                                     : entry.children_owner                 ? "publish.children_owner"
                                                                                     : entry.axes                           ? "publish.axes"
                                                                                     : entry.text && !entry.text_links_only ? "publish.text"
                                                                                                                            : "publish.image");
        else if (measured) {
            if (auto parent = resolve(entry.id)->parent; parent)
                dirty_measure(*parent);
            mark_layout_dirty(Some(entry.id), "publish.premeasured");
            changed(false, Some(entry.id));
        } else if (entry.text_links_only)
            changed(false, Some(entry.id));
        if (entry.parent_data) {
            auto parent = entry.parent ? resolve(*entry.parent) : nullptr;
            const auto &after = resolve(entry.id)->parent_data;
            if (parent && !parent->layout_strategy &&
                !ContainerLayout::measurement_changed(parent->kind, *entry.parent_data, after)) {
                dirty_arrange(*entry.parent);
                mark_layout_dirty(entry.parent, "publish.alignment");
                changed(false, entry.parent);
            } else
                changed(bool(entry.parent), entry.parent ? entry.parent : Some(UiId(entry.id)), "publish.parent_data");
        }
        if (entry.updated && !entry.created)
            ++report.updated;
    }
    for (auto id : edit.retired_)
        changed(true, Some(id), "publish.retire");
    report.retired = rstd::move(edit.retired_);
    report.revision = revision_;
    (*edit.retirement_)->entries = rstd::move(edit.entries_);
    report.retirement = Some(
        Box<UiEditRetirement>::from_raw(rstd::move(*edit.retirement_).into_raw().template cast<UiEditRetirement>()));
    return Ok(rstd::move(report));
}

auto UiEditBatch::entry(UiNodeRef ref) -> Entry * {
    if (ref.batch != owner_ || ref.index >= entries_.len()) {
        error_ = Some(UiError::InvalidId);
        return nullptr;
    }
    return &entries_[ref.index];
}

auto UiEditBatch::existing(UiId id) -> UiNodeRef {
    if (auto index = indices_.get(id))
        return { owner_, *index };
    UiNodeRef result { owner_, entries_.len() };
    entries_.push({ Some(id) });
    indices_.insert(id, result.index);
    return result;
}

auto UiEditBatch::create(LayoutKind kind, NodeStyle style) -> UiNodeRef {
    UiNodeRef result { owner_, entries_.len() };
    entries_.push({ {}, kind, Some(NodeStylePatch::all(style)) });
    return result;
}

void UiEditBatch::layout_modifiers(UiNodeRef id, Vec<UiLayoutModifier> modifiers) {
    if (auto target = entry(id))
        target->layout_modifiers = Some(rstd::move(modifiers));
}

void UiEditBatch::claim_children(UiNodeRef id, const UiTreeOwner &owner) {
    if (auto target = entry(id))
        target->children_owner = Some(owner.permit());
}

void UiEditBatch::text(UiNodeRef id, UiTextValue value, const UiTextValue &before) {
    if (auto target = entry(id))
        target->before_text = Some(UiTextValue(before));
    text(id, rstd::move(value));
}

void UiEditBatch::image(UiNodeRef id, UiImageValue value, const UiImageValue &before) {
    auto target = entry(id);
    if (!target)
        return;
    target->before_image =
        Some(UiImageValue { before.data.is_some() ? Some(ImageData(*before.data)) : None<ImageData>(), before.fit, before.sampling, before.tint, before.radial });
    image(id, rstd::move(value));
}

void UiEditBatch::text(UiNodeRef id, UiTextValue value) {
    if (auto target = entry(id)) {
        if (measured_content_)
            (*measured_content_)->remove(id.index);
        target->text = Some(rstd::move(value));
    }
}

void UiEditBatch::image(UiNodeRef id, UiImageValue value) {
    if (auto target = entry(id)) {
        if (measured_content_)
            (*measured_content_)->remove(id.index);
        target->image = Some(rstd::move(value));
    }
}

void UiEditBatch::children(UiNodeRef id, Vec<UiNodeRef> values) {
    if (auto target = entry(id)) {
        if (target->child_patch) {
            error_ = Some(UiError::InvalidValue);
            return;
        }
        target->children = Some(rstd::move(values));
    }
}

void UiEditBatch::patch_children(UiNodeRef id, UiChildListPatch patch) {
    if (auto target = entry(id)) {
        if (target->children || target->child_patch) {
            error_ = Some(UiError::InvalidValue);
            return;
        }
        target->child_patch = Some(detail::document_box<ChildPatch>(ChildPatch { rstd::move(patch) }));
    }
}

void UiEditBatch::parent_data(UiNodeRef id, ParentData value) {
    if (auto target = entry(id))
        target->parent_data = Some(rstd::move(value));
}

void UiEditBatch::preserve_mount(UiNodeRef id) {
    if (auto target = entry(id))
        target->preserve_mount = true;
}

void UiEditBatch::patch(UiNodeRef id, Box<UiStatePatch> value, NodeStateKey key) {
    if (auto target = entry(id)) {
        for (const auto &previous : target->patches)
            if (previous.key == key) {
                error_ = Some(UiError::InvalidValue);
                return;
            }
        target->patches.push({ key, rstd::move(value) });
    }
}
} // namespace vui
