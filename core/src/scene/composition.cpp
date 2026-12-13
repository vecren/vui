module vui;
import :scene.composition;

using namespace rstd::prelude;

namespace vui {
Children::Children(Vec<RenderId> ids) {
    if (!ids.is_empty())
        ids_ = Some(rstd::move(ids).into_arc());
}

auto Children::from_owned(MemoryVector<RenderId> ids) -> Children {
    Children result;
    if (!ids.is_empty())
        result.ids_ = Some(rstd::move(ids).into_arc());
    return result;
}

Children::Children(const Children &other) : ids_(other.ids_ ? Some(other.ids_->clone()) : None<Storage>()) {}

auto Children::operator=(const Children &other) -> Children & {
    if (this != &other)
        ids_ = other.ids_ ? Some(other.ids_->clone()) : None<Storage>();
    return *this;
}

GraphicsLayers::GraphicsLayers(Vec<GraphicsLayerSlot> slots) {
    if (!slots.is_empty())
        slots_ = Some(rstd::move(slots).into_arc());
}

auto GraphicsLayers::from_owned(MemoryVector<GraphicsLayerSlot> slots) -> GraphicsLayers {
    GraphicsLayers result;
    if (!slots.is_empty())
        result.slots_ = Some(rstd::move(slots).into_arc());
    return result;
}

GraphicsLayers::GraphicsLayers(const GraphicsLayers &other) : slots_(other.slots_ ? Some(other.slots_->clone()) : None<Storage>()) {}

auto GraphicsLayers::operator=(GraphicsLayers other) -> GraphicsLayers & {
    slots_ = rstd::move(other.slots_);
    return *this;
}

auto GraphicsLayers::get(Index index) const -> const GraphicsLayerProperties * {
    for (const auto &slot : values())
        if (slot.index == index)
            return &slot.properties;
    return nullptr;
}

auto GraphicsLayers::valid() const -> bool {
    Option<Index> previous;
    for (const auto &slot : values()) {
        if ((previous && slot.index <= *previous) || !slot.properties.valid())
            return false;
        previous = Some(Index(slot.index));
    }
    return true;
}

auto RenderProperties::valid() const -> bool {
    return transform.valid() && bounds.valid() && clip.valid() && clip_transform.valid() && layout_clip.valid() &&
           layout_clip_transform.valid() && content_tint.valid() && paint_color.valid() && finite(opacity) &&
           opacity >= 0 && opacity <= 1 && child_transform.valid() && graphics_layers.valid() &&
           layer_viewport_clip.valid() && layer_layout_clip.valid();
}

RenderTransaction::RenderTransaction(Data data)
    : data_(rstd::sync::Arc<Data>::make_in(memory_allocator(MemoryKind::Scene), rstd::move(data))) {}

TransactionBuilder::TransactionBuilder(TransactionHeader header) { data_.header = header; }

void TransactionBuilder::create(RenderId id, RenderProperties properties, DisplayList content, Children children) {
    data_.creates.push(RenderNode { id, properties, rstd::move(content), rstd::move(children) });
}

void TransactionBuilder::properties(RenderId id, RenderProperties value) { data_.properties.push({ id, value }); }

void TransactionBuilder::content(RenderId id, DisplayList value) { data_.contents.push({ id, rstd::move(value) }); }

void TransactionBuilder::children(RenderId id, Children value) { data_.children.push({ id, rstd::move(value) }); }

void TransactionBuilder::destroy(RenderId id) { data_.deletes.push(RenderId(id)); }

void TransactionBuilder::root(Option<RenderId> value) {
    data_.root_changed = true;
    data_.root = value;
}

auto TransactionBuilder::finish() && -> RenderTransaction { return RenderTransaction(rstd::move(data_)); }

void RenderScene::Slot::prepare_content() {
    const auto ops = node->content.operations();
    self_replay_cost = static_cast<Index>(
                           rstd::cmp::min(ops.len(), usize(replay_cost_cap - 1)).to_primitive()) +
                       1;
    content_local = node->content.local_replay();

    usize outer {};
    while (outer < ops.len() / usize(2) && ops[outer].is_Save() &&
           ops[ops.len() - outer - usize(1)].is_Restore())
        ++outer;
    // Do not scan a long, frequently replaced recording to save a few stack operations.
    constexpr usize inspection_budget { 32 };
    if (ops.len() - outer - outer > inspection_budget) {
        replay_inset = {};
        return;
    }
    // Only plain saves still open throughout the interior enclose the whole node replay.
    replay_inset = outer;
    auto depth = outer;
    for (auto i = outer; replay_inset != usize() && i < ops.len() - outer; ++i) {
        const auto &op = ops[i];
        if (op.is_Save() || op.is_SaveLayer() || op.is_SaveGraphicsLayer())
            ++depth;
        else if (op.is_Restore()) {
            --depth;
            replay_inset = rstd::cmp::min(replay_inset, depth);
        }
    }
}

auto RenderScene::Slot::replace_content(const DisplayList &content) -> DisplayList {
    auto retired = rstd::exchange(node->content, DisplayList(content));
    prepare_content();
    return retired;
}

auto RenderScene::resolve(MemoryVector<Slot> &slots, RenderId id, Serial session) -> RenderNode * {
    auto index = usize(id.slot);
    if (!id.valid() || id.session != session || index >= slots.len())
        return nullptr;
    auto &slot = slots[index];
    if (!slot.matches(id.generation))
        return nullptr;
    return &*slot.node;
}

auto RenderScene::missing_children_op(const RenderNode &node, const DisplayList &content) -> bool {
    return !node.children.values().is_empty() && !content.has_children();
}

auto RenderScene::same_layer_pixels(const RenderProperties &before, const RenderProperties &after) -> bool {
    auto content = after;
    // The pass key tracks its raster transform separately from the placement in the parent.
    content.transform = before.transform;
    content.opacity = before.opacity;
    content.clip = before.clip;
    content.layout_clip = before.layout_clip;
    content.clip_transform = before.clip_transform;
    content.layout_clip_transform = before.layout_clip_transform;
    return content == before;
}

auto RenderScene::publish(TransactionHeader header, bool content_only) -> Result<Applied, ApplyError> {
    if (content_only) {
        content_changes_base_ = Some(Serial(header.base_revision));
    } else {
        content_changes_base_ = None();
        content_changes_.clear();
    }
    ++replay_revision_;
    session_ = header.session;
    revision_ = header.revision;
    ui_revision_ = header.ui_revision;
    return Ok(Applied { session_, revision_, ui_revision_ });
}

void RenderScene::propagate_frame_queries(Index index, bool added) {
    while (index != no_parent) {
        auto &slot = slots_[usize(index)];
        const auto before = slot.has_frame_queries();
        if (added)
            ++slot.query_sources;
        else
            --slot.query_sources;
        if (before == slot.has_frame_queries())
            break;
        index = slot.parent;
    }
}

void RenderScene::propagate_replay(Index index, SubtreeReplay before, Serial revision, bool layer_pixels_changed) {
    for (;;) {
        auto &slot = slots_[usize(index)];
        const auto after = slot.replay();
        slot.replay_revision = revision;
        if (layer_pixels_changed)
            slot.layer_revision = revision;
        if (slot.parent == no_parent ||
            (after.revision == revision && before.cost == after.cost && before.local == after.local))
            return;

        index = slot.parent;
        layer_pixels_changed = true;
        auto &parent = slots_[usize(index)];
        const auto previous = parent.replay();
        parent.child_replay_cost = parent.child_replay_cost - before.cost + after.cost;
        if (before.local != after.local) {
            if (after.local)
                --parent.nonlocal_children;
            else
                ++parent.nonlocal_children;
        }
        before = previous;
    }
}

auto RenderScene::apply_incremental(const RenderTransaction::Data &data) -> Result<Applied, ApplyError> {
    bool content_only = true;
    Option<InvalidPatch> invalid;
    auto error = validate_patches(
        data.properties,
        [&](const RenderNode &node, const RenderProperties &value) -> Option<ApplyError> {
            if (!value.valid())
                return Some(ApplyError::InvalidProperties);
            content_only = content_only && node.properties == value;
            return None();
        },
        invalid);
    if (error)
        return Err(*error);
    usize changed_contents {};
    error = validate_patches(
        data.contents,
        [&](const RenderNode &node, const DisplayList &value) -> Option<ApplyError> {
            if (missing_children_op(node, value))
                return Some(ApplyError::MissingChildrenOp);
            if (!node.content.same_content(value))
                ++changed_contents;
            return None();
        },
        invalid);
    if (error)
        return Err(*error);
    if (invalid)
        return Err(invalid->error);

    // Keep replaced resources alive until the scene and its revision are committed.
    MemoryVector<DisplayList> retired { memory_allocator(MemoryKind::Scene) };
    if (retired.try_reserve_exact(changed_contents).is_err())
        return Err(ApplyError::Allocation);
    if (content_only) {
        if (changed_contents > content_changes_.len() &&
            content_changes_.try_reserve_exact(changed_contents - content_changes_.len()).is_err())
            return Err(ApplyError::Allocation);
        content_changes_.clear();
    }
    const auto replay_revision = replay_revision_ + 1;
    for (const auto &patch : data.properties) {
        auto &slot = slots_[usize(patch.id.slot)];
        auto &node = *slot.node;
        node.properties_version = data.header.revision;
        if (!content_only && node.properties != patch.value) {
            const auto before = slot.replay();
            const auto layer_pixels_changed = !same_layer_pixels(node.properties, patch.value);
            node.properties = patch.value;
            propagate_replay(patch.id.slot, before, replay_revision, layer_pixels_changed);
        }
    }
    for (const auto &patch : data.contents) {
        auto &slot = slots_[usize(patch.id.slot)];
        slot.node->content_version = data.header.revision;
        if (slot.node->content.same_content(patch.value))
            continue;
        if (content_only)
            content_changes_.push(RenderId(slot.node->id));
        const auto replay = slot.replay();
        const auto before = slot.node->content.has_frame_queries();
        retired.push(slot.replace_content(patch.value));
        const auto after = patch.value.has_frame_queries();
        if (before != after)
            propagate_frame_queries(patch.id.slot, after);
        propagate_replay(patch.id.slot, replay, replay_revision);
    }
    return publish(data.header, content_only);
}

auto RenderScene::apply_to(const RenderTransaction &transaction, bool reset) -> Result<Applied, ApplyError> {
    const auto &data = *transaction.data_;
    const auto header = data.header;
    if (!header.session || (reset ? header.session <= session_ : header.session != session_))
        return Err(ApplyError::Session);
    auto base = reset ? Serial {} : revision_;
    if (header.base_revision != base || base == ~Serial {} || header.revision != base + 1 ||
        (!reset && header.ui_revision < ui_revision_) || replay_revision_ == ~Serial {})
        return Err(ApplyError::Revision);
    if (!reset && data.creates.is_empty() && data.deletes.is_empty() && data.children.is_empty() &&
        (!data.root_changed || data.root == root_))
        return apply_incremental(data);
    const auto replay_revision = replay_revision_ + 1;
    usize size = reset ? usize {} : slots_.len();
    for (const auto &node : data.creates) {
        if (!node.id.valid() || node.id.session != header.session)
            return Err(ApplyError::InvalidId);
        if (node.id.slot >= limit_)
            return Err(ApplyError::Limit);
        auto required = usize(node.id.slot) + usize(1);
        if (required > size)
            size = required;
    }
    auto work = scratch_ ? scratch_.take().unwrap() : ApplyScratch {};
    struct ReuseScratch {
        Option<ApplyScratch> &available;
        ApplyScratch &work;
        bool retain {};
        ~ReuseScratch() {
            if (!retain)
                return;
            // Releasing replaced content may reenter. Publish scratch only after its contents are gone.
            work.slots.clear();
            if (!available) {
                work.touched.clear();
                work.queue.clear();
                available = Some(rstd::move(work));
            }
        }
    } reuse { scratch_, work };
    auto &candidate = work.slots;
    auto &touched = work.touched;
    auto &queue = work.queue;
    if (candidate.try_reserve_exact(size).is_err() || touched.try_reserve_exact(size).is_err() ||
        queue.try_reserve_exact(size).is_err())
        return Err(ApplyError::Allocation);
    for (usize i {}; i < size; ++i) {
        Slot slot;
        if (!reset && i < slots_.len()) {
            const auto &old = slots_[i];
            slot.generation = old.generation;
            if (old.node.is_some()) {
                slot.node = Some(RenderNode(*old.node));
                slot.replay_inset = old.replay_inset;
                slot.replay_revision = old.replay_revision;
                slot.layer_revision = old.layer_revision;
                slot.self_replay_cost = old.self_replay_cost;
                slot.content_local = old.content_local;
            }
        }
        candidate.push(rstd::move(slot));
        touched.push(0);
    }
    auto mark = [&](RenderId id, unsigned mask) -> Option<ApplyError> {
        if (!id.valid() || id.session != header.session)
            return Some(ApplyError::InvalidId);
        if (usize(id.slot) >= size)
            return Some(ApplyError::Missing);
        auto &flags = touched[usize(id.slot)];
        if ((flags & mask) != 0)
            return Some(ApplyError::Duplicate);
        flags = static_cast<unsigned char>(flags | mask);
        return None();
    };
    for (auto id : data.deletes) {
        auto error = mark(id, 8);
        if (error.is_some())
            return Err(*error);
        if (!resolve(candidate, id, header.session))
            return Err(ApplyError::StaleId);
        candidate[usize(id.slot)].node = None();
    }
    for (const auto &node : data.creates) {
        auto error = mark(node.id, 7);
        if (error.is_some())
            return Err(*error);
        auto &slot = candidate[usize(node.id.slot)];
        if (slot.node.is_some())
            return Err(ApplyError::Duplicate);
        if (node.id.generation <= slot.generation)
            return Err(ApplyError::StaleId);
        auto copy = node;
        copy.properties_version = copy.content_version = copy.children_version = header.revision;
        slot.generation = copy.id.generation;
        slot.node = Some(rstd::move(copy));
        slot.replay_revision = replay_revision;
        slot.layer_revision = replay_revision;
        slot.prepare_content();
    }
    for (const auto &patch : data.properties) {
        auto error = mark(patch.id, 1);
        if (error.is_some())
            return Err(*error);
        auto node = resolve(candidate, patch.id, header.session);
        if (!node)
            return Err(ApplyError::StaleId);
        if (node->properties != patch.value) {
            auto &slot = candidate[usize(patch.id.slot)];
            slot.replay_revision = replay_revision;
            if (!same_layer_pixels(node->properties, patch.value))
                slot.layer_revision = replay_revision;
        }
        node->properties = patch.value;
        node->properties_version = header.revision;
    }
    for (const auto &patch : data.contents) {
        auto error = mark(patch.id, 2);
        if (error.is_some())
            return Err(*error);
        auto node = resolve(candidate, patch.id, header.session);
        if (!node)
            return Err(ApplyError::StaleId);
        node->content_version = header.revision;
        if (!node->content.same_content(patch.value)) {
            auto &slot = candidate[usize(patch.id.slot)];
            slot.replay_revision = replay_revision;
            slot.layer_revision = replay_revision;
            slot.replace_content(patch.value);
        }
    }
    for (const auto &patch : data.children) {
        auto error = mark(patch.id, 4);
        if (error.is_some())
            return Err(*error);
        auto node = resolve(candidate, patch.id, header.session);
        if (!node)
            return Err(ApplyError::StaleId);
        if (!(node->children.values() == patch.value.values())) {
            auto &slot = candidate[usize(patch.id.slot)];
            slot.replay_revision = replay_revision;
            slot.layer_revision = replay_revision;
        }
        node->children = patch.value;
        node->children_version = header.revision;
    }
    auto root = reset ? Option<RenderId> {} : root_;
    if (data.root_changed)
        root = data.root;
    usize count {};
    for (auto &slot : candidate) {
        if (slot.node.is_none())
            continue;
        ++count;
        const auto &node = *slot.node;
        if (node.content.has_frame_queries())
            slot.query_sources = 1;
        if (!node.properties.valid())
            return Err(ApplyError::InvalidProperties);
        if (missing_children_op(node, node.content))
            return Err(ApplyError::MissingChildrenOp);
        for (auto child : node.children.values()) {
            if (!resolve(candidate, child, header.session))
                return Err(ApplyError::Missing);
            auto &incoming = candidate[usize(child.slot)].parent;
            if (incoming != no_parent)
                return Err(ApplyError::MultipleParents);
            incoming = node.id.slot;
        }
    }
    if (root.is_some()) {
        if (!resolve(candidate, *root, header.session) || candidate[usize(root->slot)].parent != no_parent)
            return Err(ApplyError::Root);
    } else if (count != usize())
        return Err(ApplyError::Root);
    for (usize i {}; i < size; ++i)
        if (candidate[i].node.is_some() && candidate[i].parent == no_parent)
            queue.push(static_cast<Index>(i.to_primitive()));
    for (usize head {}; head < queue.len(); ++head) {
        auto index = usize(queue[head]);
        for (auto child : candidate[index].node->children.values())
            queue.push(Index(child.slot));
    }
    if (queue.len() != count)
        return Err(ApplyError::Cycle);
    for (usize i {}; i < size; ++i)
        if (candidate[i].node.is_some() && candidate[i].parent == no_parent &&
            (root.is_none() || i != usize(root->slot)))
            return Err(ApplyError::Unreachable);
    for (auto i = queue.len(); i != usize();) {
        i -= usize(1);
        const auto &child = candidate[usize(queue[i])];
        if (child.parent == no_parent)
            continue;
        auto &parent = candidate[usize(child.parent)];
        const auto replay = child.replay();
        parent.child_replay_cost += replay.cost;
        parent.replay_depth = rstd::cmp::max(parent.replay_depth, replay.depth + 1);
        if (!replay.local)
            ++parent.nonlocal_children;
        if (replay.revision == replay_revision) {
            parent.replay_revision = replay_revision;
            parent.layer_revision = replay_revision;
        }
        if (child.has_frame_queries())
            ++parent.query_sources;
    }
    candidate = rstd::exchange(slots_, rstd::move(candidate));
    root_ = root;
    reuse.retain = !reset;
    return publish(header);
}

RenderScene::RenderScene(Serial session, Index node_limit) : session_(session), limit_(node_limit) {}

RenderScene::~RenderScene() = default;

auto RenderScene::content_changes_since(Serial revision) const [[clang::lifetimebound]] -> Option<slice<RenderId>> {
    if (revision == revision_)
        return Some(slice<RenderId> {});
    if (content_changes_base_ && revision == *content_changes_base_)
        return Some(content_changes_.as_slice());
    return None();
}

auto RenderScene::frame_node(RenderId id) const -> Option<FrameNode> {
    const auto view = read_node(id);
    if (!view)
        return None();
    return Some(FrameNode { view.node(), view.operations(), view.has_frame_queries() });
}

auto RenderScene::apply(const RenderTransaction &transaction) -> Result<Applied, ApplyError> {
    return apply_to(transaction, false);
}

auto RenderScene::reset(const RenderTransaction &snapshot) -> Result<Applied, ApplyError> { return apply_to(snapshot, true); }
} // namespace vui
