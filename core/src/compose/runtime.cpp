module vui.compose;
import :inputs;
import :modifier.chain;
import :types;
import :runtime;
import :locale;
import :element;
import :statistics;
using namespace rstd::prelude;
using vui::compose::detail::make_composition_rc;
using vui::compose::detail::composition_allocator;
using vui::compose::detail::CompositionBox;
using namespace rstd::literals;
using rstd::rc::Rc;

namespace vui::compose {
namespace {
constexpr auto operator|(RecomposeReason a, RecomposeReason b) -> RecomposeReason {
    return RecomposeReason(unsigned(a) | unsigned(b));
}

auto invalidation_reason(const ScopeState &scope) -> RecomposeReason {
    auto reason = RecomposeReason::None;
    if (scope.causes[unsigned(ScopeInvalidation::Observed)] || scope.causes[unsigned(ScopeInvalidation::Computed)])
        reason = reason | RecomposeReason::ObservedState;
    if (scope.causes[unsigned(ScopeInvalidation::Explicit)])
        reason = reason | RecomposeReason::Explicit;
    if (scope.causes[unsigned(ScopeInvalidation::Content)])
        reason = reason | RecomposeReason::ContentChanged;
    return reason;
}
}

void ComposeBuild::trace_scope(const ScopeState &scope, source_location source, RecomposeActivity activity,
                               RecomposeReason reason, bool precompose, [[maybe_unused]] const ElementData *element) {
#if LITO_FEAT_COMPOSE_STATISTICS
    if (statistics_)
        statistics_.get()->scope(source, element ? element->diagnostic_call_name() : nullptr, activity, precompose || speculative);
#endif
    if (!tracing())
        return;
    if (trace_.entries.len() >= trace_capacity_) {
        if (trace_.omitted != ~Serial {})
            ++trace_.omitted;
        return;
    }
    if (!scope.trace_anchor)
        scope.trace_anchor = new_session();
    trace_.entries.push({ 0, 0, scope.trace_anchor, source, activity, reason, precompose || speculative });
}

void ComposeBuild::trace_retained(const ComposeInstance &instance, RecomposeActivity activity) {
    if ((tracing()
#if LITO_FEAT_COMPOSE_STATISTICS
         || statistics_
#endif
         ) &&
        instance.scope)
        trace_scope(*instance.scope.get(), element_data(instance.element).source, activity, {}, element_data(instance.element).precompose, &element_data(instance.element));
}

void CompositionRuntime::stage_trace(ComposeBuild &build) const {
#if LITO_FEAT_COMPOSE_STATISTICS
    if (auto value = statistics_.upgrade(); value && (*value)->active)
        build.statistics_ = value.take().unwrap();
#endif
    if (trace_capacity_ == usize())
        return;
    build.trace_capacity_ = trace_capacity_ - trace_.entries.len();
    build.lazy_trace_capacity_ = trace_capacity_ - trace_.lazy_slots.len();
    build.trace_generation_ = trace_generation_;
}

void CompositionRuntime::publish_trace(ComposeBuild &build, Serial revision) {
    if (!build.tracing() || build.trace_generation_ != trace_generation_)
        return;
    trace_.omitted += rstd::min(build.trace_.omitted, ~Serial {} - trace_.omitted);
    trace_.lazy_slots_omitted += rstd::min(build.trace_.lazy_slots_omitted, ~Serial {} - trace_.lazy_slots_omitted);
    if (trace_.lazy_slots.is_empty())
        trace_.lazy_slots = rstd::move(build.trace_.lazy_slots);
    else
        for (const auto &entry : build.trace_.lazy_slots)
            trace_.lazy_slots.push(LazySlotTraceEntry(entry));
    for (auto &entry : build.trace_.entries) {
        entry.attempt = attempt_;
        entry.revision = revision;
    }
    if (trace_.entries.is_empty()) {
        trace_.entries = rstd::move(build.trace_.entries);
        return;
    }
    for (auto &entry : build.trace_.entries)
        trace_.entries.push(rstd::move(entry));
}

auto SavedScopeCursor::address(Key key) const -> SavedAddress {
    SavedAddress address(rstd::move(key));
    if (item && item->component_type == rstd::any::TypeId::of<DynamicComponentType>())
        address.path.push({ Key { Serial {} }, static_cast<Index>(item->kind), static_cast<Index>(item->layout), item->component_type, item->dynamic_type });
    auto append = [&](auto &&self, const SavedPathFrame *frame) -> void {
        if (!frame)
            return;
        self(self, frame->parent);
        const auto &data = *frame->element;
        auto position = [&]() -> Key {
            if (data.kind == ElementKind::Movable)
                return Key(rstd::format("m{}", data.movable->identity).as_str());
            if (data.has_item_identity()) {
                auto outer = data.item->key ? rstd::format("k{}", data.item->key->encoded().as_str())
                                            : data.item->identity->memory_key().encoded();
                auto inner = data.key ? data.key->encoded() : String {};
                // The item's only child keeps its slot when the item moves between occurrences of a loop.
                if (data.identity)
                    inner = rstd::format("c{}", data.identity->memory_key(Some(Key(inner.as_str()))).encoded().as_str());
                return Key(rstd::format("i{}/{}", outer.as_str(), inner.as_str()).as_str());
            }
            if (data.identity)
                return data.identity->memory_key(data.key ? Some(Key(*data.key)) : None<Key>());
            if (data.key)
                return Key(rstd::format("k{}", data.key->encoded().as_str()).as_str());
            return Key(Serial(frame->position.to_primitive()));
        };
        const auto type = data.kind == ElementKind::Custom ? data.adapter->type : data.component_type;
        address.path.push({ position(), static_cast<Index>(data.kind), static_cast<Index>(data.layout), type, data.dynamic_type });
    };
    append(append, path);
    return address;
}

auto ComposeBuild::observe(vui::state::GraphView graph) -> ComposeResult<vui::state::ObservationBatch *> {
    for (auto &entry : observations)
        if (entry.graph.id() == graph.id())
            return Ok(&entry.batch);
    auto batch = layout_drafting ? session.document().observe_layout_composition(graph)
                                 : vui::state::ObservationBatch::begin(graph);
    if (batch.is_err())
        return Err(state_error(batch.unwrap_err()));
    observations.push({ graph, batch.unwrap() });
    return Ok(&observations[observations.len() - usize(1)].batch);
}

auto ScopeState::can_validate() const -> bool {
    return !precomposed && causes[unsigned(ScopeInvalidation::Computed)] &&
           !causes[unsigned(ScopeInvalidation::Observed)] && !causes[unsigned(ScopeInvalidation::Explicit)] &&
           !causes[unsigned(ScopeInvalidation::Content)];
}

void ScopeState::settle(Serial through) {
    consumed = through;
    dirty = invalidation != through;
    for (auto &cause : causes)
        if (cause <= through)
            cause = 0;
}

auto ComposeBuild::validate_reads(const ScopeState &scope) -> bool {
    if (!scope.can_validate())
        return false;
    bool checked {};
    const auto invalidation = scope.invalidation;
    for (const auto &read : scope.reads) {
        if (read.watch->invalidated <= scope.consumed)
            continue;
        if (!read.version)
            return false;
        auto batch = observe(read.watch->subscription.graph());
        if (batch.is_err())
            return false;
        auto same = batch.unwrap()->validate_version(read.watch->id, read.version);
        if (same.is_err() || !same.unwrap())
            return false;
        checked = true;
    }
    return checked && scope.invalidation == invalidation;
}

auto SlotTable::group(Serial anchor) const -> const ComposeInstance * {
    auto found = groups_.get(anchor);
    return found ? **found : nullptr;
}

auto SlotTable::node_source(UiId node) const -> Option<NodeSource> {
    auto entries = groups_.values();
    while (auto entry = entries.next()) {
        const auto &instance = ***entry;
        if (!instance.id || *instance.id != node)
            continue;
        NodeSource trace { element_data(instance.element).source, {} };
        for (auto *parent = group(instance.parent); parent; parent = group(parent->parent)) {
            const auto &data = element_data(parent->element);
            if (data.kind == ElementKind::Component)
                trace.components.push({ data.source, data.diagnostic_call_name() });
        }
        return Some(rstd::move(trace));
    }
    return None();
}

auto SlotTable::mutable_group(Serial anchor) -> ComposeInstance * {
    auto found = groups_.get(anchor);
    return found ? **found : nullptr;
}

auto SlotTable::stamp(Serial anchor) const -> Serial {
    auto found = invalidations_.get(anchor);
    return found ? **found : Serial {};
}

void SlotTable::invalidate(ScopeState &scope, ScopeInvalidation cause) {
    scope.causes[unsigned(cause)] = ++scope.invalidation;
    scope.dirty = true;
    if (!scope.precomposed)
        if (auto instance = scope.instance.upgrade(); instance && (*instance)->scope.get() == &scope)
            invalidate(**instance);
}

void SlotTable::invalidate(const ComposeInstance &instance) {
    if (!instance.detached && !element_data(instance.element).precompose && group(instance.anchor) == &instance)
        invalidations_.insert(instance.anchor, ++sequence_);
}

void SlotTable::settle(Serial anchor, Serial stamp) {
    auto current = invalidations_.get(anchor);
    if (current && **current == stamp)
        invalidations_.remove(anchor);
}

void SlotTable::place(Rc<ComposeInstance> &instance, Serial parent, usize position) {
    auto &value = *instance.get();
    value.parent = parent;
    value.position = position;
    if (!groups_.contains_key(value.anchor)) {
        groups_.insert(value.anchor, &value);
        if (element_data(value.element).kind == ElementKind::Movable)
            movable_.insert(element_data(value.element).movable->identity, instance.downgrade());
    }
    if (!value.detached && element_data(value.element).reference)
        references_.insert(reference_key(element_data(value.element).reference->link().get()), &value);
    if (element_data(value.element).precompose || value.detached_parent)
        detached_.insert(value.anchor, &value);
    else if (!detached_.is_empty())
        detached_.remove(value.anchor);
}

void SlotTable::release_reference(const ComposeInstance &group) {
    if (element_data(group.element).reference) {
        const auto key = reference_key(element_data(group.element).reference->link().get());
        if (reference(key) == &group)
            references_.remove(key);
    }
}

void SlotTable::remove(const Rc<ComposeInstance> &instance, const ComposeBuild *build) {
    if ((build && build->retains(instance)) || group(instance->anchor) != instance.get())
        return;
    for (const auto &child : instance->children)
        remove(child, build);
    if (instance->detached_children)
        for (const auto &child : (*instance->detached_children)->slots)
            remove(child, build);
    release_reference(*instance);
    if (element_data(instance->element).kind == ElementKind::Movable)
        movable_.remove(element_data(instance->element).movable->identity);
    invalidations_.remove(instance->anchor);
    if (instance->subcompose_index)
        subcompositions_.remove(instance->anchor);
    detached_.remove(instance->anchor);
    groups_.remove(instance->anchor);
}

auto SlotTable::movable(Serial identity) const -> Rc<ComposeInstance> {
    if (auto found = movable_.get(identity))
        if (auto instance = (**found).upgrade())
            return instance.unwrap();
    return {};
}

auto SlotTable::reference(Serial key) const -> const ComposeInstance * {
    auto found = references_.get(key);
    return found ? **found : nullptr;
}

auto SlotTable::validate_detached(UiDocument &document) const -> bool {
    // The tree owner protects attached children. Detached native roots can be removed externally.
    auto iter = detached_.values();
    while (auto entry = iter.next()) {
        const auto &group = ***entry;
        if (group.id && !document.valid(*group.id))
            return false;
        for (const auto &child : group.children) {
            if (element_data(child->element).precompose)
                continue;
            if (child->id) {
                if (!document.valid(*child->id))
                    return false;
            } else {
                for (auto id : child->roots)
                    if (!document.valid(id))
                        return false;
            }
            for (auto id : child->overlays)
                if (!document.valid(id))
                    return false;
        }
    }
    return true;
}

void SlotTable::clear() {
    groups_.clear();
    invalidations_.clear();
    subcompositions_.clear();
    movable_.clear();
    references_.clear();
    detached_.clear();
}

void ComposeBuild::index_invalidations() {
    const auto index = [&](Serial anchor) {
        if (routes_.contains_key(anchor))
            return;
        routes_.insert(anchor, {});
        for (auto child = slots->group(anchor); child && child->parent; child = slots->group(child->parent)) {
            if (auto route = routes_.get_mut(child->parent)) {
                (*route)->children.push(usize(child->position));
                break;
            }
            InvalidationRoute route;
            route.children.push(usize(child->position));
            routes_.insert(child->parent, rstd::move(route));
        }
    };
    auto invalid = slots->invalidations();
    while (auto entry = invalid.next())
        index(*entry->template get<0>());
    auto requests = slots->subcompositions_.iter();
    while (auto entry = requests.next()) {
        auto anchor = *entry->template get<0>();
        index(anchor);
        (*routes_.get_mut(anchor))->subcomposition = entry->template get<1>()->clone();
    }
    auto drafts = layout_drafts_.iter();
    while (auto entry = drafts.next())
        index(*entry->template get<0>());
    auto routes = routes_.values_mut();
    while (auto route = routes.next()) {
        auto &children = (*route)->children;
        if (children.len() > usize(1))
            rstd::slice_::sort_unstable_by(children.as_mut_slice().as_mut_ref(), [](usize a, usize b) {
                return a < b;
            });
    }
}

void ComposeBuild::on_subcompose_commit(Serial anchor, const Rc<SlotTable::SubcomposeRequest> &request) {
    actions.push(CommitAction::make(
        [table = slots.clone(), anchor, request = request.clone()
#if LITO_FEAT_COMPOSE_STATISTICS
                                            ,
         statistics = statistics_.downgrade()
#endif
    ](CommittedContext &context) mutable
            -> ComposeResult<empty> {
            auto &pending = table.get()->subcompositions_;
            auto current = pending.get(anchor);
            if (!current || (*current)->get() != request.get())
                return Ok(empty {});
            pending.remove(anchor);
            auto result = (*request.get()->committed)(context);
#if LITO_FEAT_COMPOSE_STATISTICS
            if (result.is_ok())
                if (auto value = statistics.upgrade())
                    if (auto *parent = table->group(anchor); parent && !parent->layout_subcompose_environment)
                        if (auto *row = value->get()->window(element_data(parent->element).source, request->cause))
                            ++row->committed;
#endif
            return result;
        }));
}

auto ComposeBuild::discards(const ComposeInstance &instance) const -> bool {
    for (auto current = &instance; current; current = slots->group(current->parent)) {
        for (const auto &claim : claims)
            if (claim.instance.get() == current)
                return false;
        if (retired_anchors_.contains_key(current->anchor))
            return true;
    }
    return false;
}

auto ComposeBuild::claim_movable(Rc<MovableIdentity> identity, Rc<ComposeInstance> instance, bool relocating)
    -> ComposeResult<usize> {
    auto owner = identity->owner.upgrade();
    if (owner.is_some() && !owner->get()->closed && owner->get()->lifetime.alive() && owner->get() != signal.get()) {
        auto error = ComposeError(ComposeStage::Key);
        error.operation = String::make("movable content belongs to another composition"_str);
        return Err(rstd::move(error));
    }
    for (const auto &claim : claims)
        if (claim.identity.get() == identity.get()) {
            auto error = ComposeError(ComposeStage::Key);
            error.operation = String::make("movable content is emitted more than once"_str);
            return Err(rstd::move(error));
        }
    auto position = claims.len();
    MovableClaim claim { rstd::move(identity), rstd::move(instance) };
    claim.relocating = relocating;
    auto previous = slots->movable(claim.identity->identity);
    if (previous) {
        committed_roots(*previous, claim.before);
        committed_overlays(*previous, claim.before);
    }
    claims.push(rstd::move(claim));
    return Ok(position);
}

auto ComposeBuild::claim_reused(const Rc<ComposeInstance> &instance, bool root_claimed) -> ComposeResult<empty> {
    if (!instance->has_movable())
        return Ok(empty {});
    if (!root_claimed && element_data(instance->element).kind == ElementKind::Movable) {
        auto claimed = claim_movable(element_data(instance->element).movable.clone(), instance.clone());
        if (claimed.is_err())
            return Err(claimed.unwrap_err());
        committed_roots(*instance, claims[claimed.unwrap()].after);
        committed_overlays(*instance, claims[claimed.unwrap()].after);
    }
    for (auto position : instance->movable_children) {
        auto claimed = claim_reused(instance->children[position]);
        if (claimed.is_err())
            return claimed;
    }
    return Ok(empty {});
}

auto ComposeBuild::retains(const Rc<ComposeInstance> &instance) const -> bool {
    for (const auto &claim : claims)
        if (claim.instance.get() == instance.get())
            return true;
    return false;
}

auto ComposeBuild::retains_call_scope(const ScopeState *scope) const -> bool {
    for (const auto &call : evaluated_calls)
        if (call.adopted == scope)
            return true;
    return false;
}

auto ComposeBuild::preserve_moves() -> ComposeResult<empty> {
    for (const auto &claim : claims) {
        if (claim.relocating) {
            bool vacated {};
            for (auto group = claim.instance.get(); group; group = slots->group(group->parent)) {
                if (group != claim.instance.get()) {
                    bool retained {};
                    for (const auto &other : claims)
                        retained |= other.instance.get() == group;
                    if (retained)
                        break;
                }
                vacated = retired_anchors_.contains_key(group->anchor);
                for (const auto &entry : parked)
                    vacated |= entry.get() == group;
                if (vacated)
                    break;
            }
            if (!vacated) {
                auto error = ComposeError(ComposeStage::Key);
                error.operation = String::make("movable content is emitted more than once"_str);
                return Err(rstd::move(error));
            }
        }
        for (const auto &root : claim.after) {
            if (root.existing.is_none())
                continue;
            bool retained {};
            for (const auto &previous : claim.before)
                retained |= previous.existing == root.existing;
            if (!retained)
                continue;
            auto mount = session.document().mount_state(*root.existing);
            if (mount.is_err())
                return Err(ComposeError(ComposeStage::External, Some(mount.unwrap_err())));
            if (mount->mounted)
                edit.preserve_mount(edit.existing(*root.existing));
        }
    }
    return Ok(empty {});
}

auto ComposeBuild::retired_roots() const -> Vec<UiId> {
    Vec<UiId> roots;
    auto collect = [&](auto &&self, const Rc<ComposeInstance> &instance, bool covered) -> void {
        if (retains(instance))
            return;
        if (element_data(instance->element).precompose || element_data(instance->element).overlay == OverlayRole::Portal)
            covered = false;
        if (!covered && instance->id) {
            bool included {};
            for (auto id : roots)
                included |= id == *instance->id;
            if (!included)
                roots.push(UiId(*instance->id));
            covered = true;
        }
        for (const auto &child : instance->children)
            self(self, child, covered);
        if (instance->detached_children)
            for (const auto &child : (*instance->detached_children)->slots)
                self(self, child, false);
    };
    for (const auto &instance : retired)
        collect(collect, instance, false);
    return roots;
}

auto ComposeBuild::capture_item_state(const ComposeInstance &instance) -> ComposeResult<empty> {
    if (!instance.saved_activation || !instance.saved_activation->valid || !element_data(instance.element).saved_item)
        return Ok(empty {});
    for (const auto &saved : saved_items_)
        if (saved.activation.get() == instance.saved_activation.get())
            return Ok(empty {});
    Rc<SavedItemValues> values;
    auto capture = [&](auto &&self, const ComposeInstance &current) -> ComposeResult<empty> {
        if (current.scope && !current.scope->precomposed) {
            for (const auto &slot : current.scope->saved_slots) {
                auto payload = slot.capture(*this, *slot.slot);
                if (payload.is_err())
                    return Err(payload.unwrap_err());
                if (!values)
                    values = make_composition_rc<SavedItemValues>();
                values.get()->values.push({ SavedAddress(slot.address), payload.unwrap() });
            }
        }
        for (const auto &child : current.children) {
            if (element_data(child->element).saved_item || retains(child))
                continue;
            auto saved = self(self, *child);
            if (saved.is_err())
                return saved;
        }
        return Ok(empty {});
    };
    auto captured = capture(capture, instance);
    if (captured.is_err())
        return captured;
    saved_items_.push(
        { element_data(instance.element).saved_item->holder.clone(), instance.saved_activation.clone(), rstd::move(values) });
    return Ok(empty {});
}

auto ComposeBuild::stage_saved_items(ComposeDraft &draft) -> ComposeResult<empty> {
    auto discarded = [&](auto &&self, const Rc<ComposeInstance> &instance) -> ComposeResult<empty> {
        if (retains(instance))
            return Ok(empty {});
        auto captured = capture_item_state(*instance);
        if (captured.is_err())
            return captured;
        for (const auto &child : instance->children) {
            auto result = self(self, child);
            if (result.is_err())
                return result;
        }
        return Ok(empty {});
    };
    for (const auto &instance : retired) {
        auto staged = discarded(discarded, instance);
        if (staged.is_err())
            return staged;
    }
    for (const auto &instance : parked) {
        auto staged = discarded(discarded, instance);
        if (staged.is_err())
            return staged;
    }
    Vec<const SavedItemSource *> writers;
    auto stage = [&](auto &&self, ComposeDraft &current) -> ComposeResult<empty> {
        if (current.reused)
            return Ok(empty {});
        const auto &data = element_data(current.element);
        if (data.precompose)
            return capture_item_state(*current.instance);
        if (data.saved_item && !current.saveable_read_only && !current.instance->saved_activation) {
            const auto &source = *data.saved_item;
            bool conflict = source.holder->has_writer(source.key);
            for (const auto *writer : writers)
                if (source.same(*writer)) {
                    conflict = true;
                    break;
                }
            if (conflict) {
                auto error = ComposeError(ComposeStage::Key);
                error.source = data.source;
                error.operation = String::make("duplicate saveable state writer"_str);
                error.path = source.key.label();
                return Err(rstd::move(error));
            }
            writers.push(&source);
            current.new_saved_activation = make_composition_rc<SavedItemActivation>(SavedItemActivation { Key(source.key) });
        }
        for (auto &child : current.children) {
            auto result = self(self, *child.get());
            if (result.is_err())
                return result;
        }
        return Ok(empty {});
    };
    return stage(stage, draft);
}

void ComposeBuild::apply_saved_items(ComposeDraft &draft) {
    for (auto &saved : saved_items_)
        saved.holder.get()->save(*saved.activation.get(), rstd::move(saved.values));
    auto activate = [&](auto &&self, ComposeDraft &current) -> void {
        if (current.reused)
            return;
        const auto &data = element_data(current.element);
        auto &instance = *current.instance.get();
        if (data.precompose) {
            instance.saved_activation.reset();
            instance.saved_preview = current.saved_preview.clone();
            return;
        }
        if (current.saveable_read_only)
            instance.saved_preview = current.saved_preview.clone();
        else
            instance.saved_preview.reset();
        if (current.new_saved_activation) {
            auto holder = data.saved_item->holder.clone();
            holder.get()->activate(current.new_saved_activation);
            instance.saved_activation = rstd::move(current.new_saved_activation);
        }
        for (auto &child : current.children)
            self(self, *child.get());
    };
    activate(activate, draft);
}

auto ComposeBuild::needs_visit(const ComposeInstance &instance, const CompositionEnvironment &environment) const -> bool {
    return !element_data(instance.element).precompose &&
           (instance.detached || routes_.contains_key(instance.anchor) || slots->stamp(instance.anchor) ||
            environment.changed(instance.inherited_reads.as_slice()));
}

void ComposeBuild::append_roots(const ComposeDraft &draft, Vec<ComposeRoot> &roots) {
    if (draft.roots_unchanged)
        committed_roots(*draft.instance, roots);
    else
        for (auto root : draft.roots)
            roots.push(rstd::move(root));
}

void ComposeBuild::committed_overlays(const ComposeInstance &instance, Vec<ComposeRoot> &overlays) {
    if (!element_data(instance.element).precompose)
        for (auto id : instance.overlays)
            overlays.push({ {}, Some(id) });
}

void ComposeBuild::append_overlays(const ComposeDraft &draft, Vec<ComposeRoot> &overlays) {
    if (draft.overlays_unchanged)
        committed_overlays(*draft.instance, overlays);
    else
        for (auto root : draft.overlays)
            overlays.push(rstd::move(root));
}

auto ComposeBuild::same_roots(const ComposeInstance &before, const ComposeDraft &after) -> bool {
    if (after.roots_unchanged && &before == after.instance.get())
        return true;
    const auto count = [](const ComposeInstance &group) {
        return element_data(group.element).precompose ? usize() : group.id ? usize(1)
                                                                           : group.roots.len();
    };
    const auto at = [](const ComposeInstance &group, usize index) -> UiId {
        return group.id ? *group.id : group.roots[index];
    };
    auto len = count(before);
    if (len != (after.roots_unchanged ? count(*after.instance) : after.roots.len()))
        return false;
    for (usize i {}; i < len; ++i)
        if (Some(at(before, i)) != (after.roots_unchanged ? Some(at(*after.instance, i)) : after.roots[i].existing))
            return false;
    return true;
}

auto ComposeBuild::same_roots(const Vec<ComposeRoot> &before, const Vec<ComposeRoot> &after) -> bool {
    if (before.len() != after.len())
        return false;
    for (usize i {}; i < before.len(); ++i)
        if (after[i].existing.is_none() || before[i].existing != after[i].existing)
            return false;
    return true;
}

void ComposeBuild::children(UiNodeRef node, const Vec<ComposeRoot> &roots) {
    auto child_ref = [&](const ComposeRoot &root) {
        return root.prepared ? *root.prepared : edit.existing(*root.existing);
    };
    const auto existing = edit.existing_id(node);
    if (existing && !roots.is_empty()) {
        auto committed = session.document().child_ids(*existing);
        if (committed.is_ok() && !committed->is_empty()) {
            const auto before = committed.unwrap();
            using ChildIndices = rstd::collections::HashMap<Index, usize>;
            Option<ChildIndices> indices;
            auto retained_index = [&](const ComposeRoot &root, usize expected) -> Option<usize> {
                const auto id = root.prepared ? edit.existing_id(*root.prepared) : root.existing;
                if (!id)
                    return None();
                if (expected < before.len() && before[expected] == *id)
                    return Some(expected);
                if (expected + usize(1) < before.len() && before[expected + usize(1)] == *id)
                    return Some(expected + usize(1));
                if (!indices) {
                    indices = Some(ChildIndices::with_capacity(before.len()));
                    for (usize i {}; i < before.len(); ++i)
                        indices->insert(before[i].slot, i);
                }
                auto found = indices->get(id->slot);
                return found && before[**found] == *id ? Some(usize(**found)) : None<usize>();
            };
            UiChildListPatch patch;
            usize first {}, count {}, next_root {};
            for (usize i {}; i < roots.len(); ++i) {
                auto retained = retained_index(roots[i], first + count);
                if (!retained)
                    continue;
                if (i != next_root || *retained != first + count) {
                    if (count != usize())
                        patch.retain(first, count);
                    while (next_root < i)
                        patch.insert(child_ref(roots[next_root++]));
                    first = *retained;
                    count = usize();
                }
                ++count;
                ++next_root;
            }
            if (count != usize()) {
                if (count == before.len() && count == roots.len())
                    return;
                patch.retain(first, count);
                while (next_root < roots.len())
                    patch.insert(child_ref(roots[next_root++]));
                edit.patch_children(node, rstd::move(patch));
                return;
            }
        }
    }
    Vec<UiNodeRef> refs;
    refs.reserve(roots.len());
    for (const auto &root : roots)
        refs.push(child_ref(root));
    edit.children(node, rstd::move(refs));
}

auto CompositionContext::identity(Serial site) -> CallIdentity {
    auto value = CallIdentity(site);
    for (const auto &group : groups_)
        value.groups.push(Key(group));
    for (auto &entry : occurrences_)
        if (entry.identity.same_group(value)) {
            value.occurrence = entry.next++;
            return value;
        }
    occurrences_.push({ CallIdentity(value), 1 });
    return value;
}

auto CompositionContext::value_group(Serial site) -> GroupGuard {
    auto depth = groups_.len();
    auto occurrence = identity(site).occurrence;
    groups_.push(Key { site });
    groups_.push(Key { occurrence });
    return GroupGuard(*this, depth);
}

ObserverCall::ObserverCall(CallIdentity identity, rstd::any::TypeId type, rstd::source_location source,
                           Rc<ComponentParameters> parameters, Rc<ViewFunction> view)
    : record_(make_composition_rc<ElementData>()) {
    require(view && view->observer, "expected a nonvisual compose invocation"_str, source);
    auto &call = *record_.get();
    call.kind = ElementKind::Observer;
    call.identity = Some(rstd::move(identity));
    call.source = source;
    call.component_type = type;
    call.parameters = rstd::move(parameters);
    call.view = rstd::move(view);
}

void CompositionContext::observe(ObserverCall call) {
    if (draft_.observers.len() >= usize(65536))
        fail(ComposeError(ComposeStage::Limit), call.record_->source);
    draft_.observers.push(rstd::move(call));
}

auto CompositionContext::slot(Key key) -> Key {
    auto value = CallIdentity();
    for (const auto &group : groups_)
        value.groups.push(Key(group));
    return value.memory_key(Some(rstd::move(key)));
}

auto CompositionContext::group(Key key, Serial site, rstd::source_location source) -> GroupGuard {
    auto depth = groups_.len();
    auto visit = CallIdentity(site);
    for (const auto &group : groups_)
        visit.groups.push(Key(group));
    visit.groups.push(Key(key));
    for (const auto &previous : groups_seen_)
        if (previous.same_group(visit)) {
            auto error = ComposeError(ComposeStage::Key);
            error.operation = String::make("duplicate composition group"_str);
            fail(rstd::move(error), source);
        }
    groups_seen_.push(rstd::move(visit));
    groups_.push(Key { site });
    groups_.push(rstd::move(key));
    return GroupGuard(*this, depth);
}

auto CompositionContext::node(Key key) -> ComposeResult<NodeRef> {
    auto slot = draft_.memory<Rc<NodeLink>>(MemoryKind::Node, rstd::move(key), []() -> ComposeResult<Rc<NodeLink>> {
        return Ok(make_composition_rc<NodeLink>());
    });
    if (slot.is_err())
        return Err(slot.unwrap_err());
    auto owned = slot.unwrap();
    return Ok(NodeRef(owned.get()->payload.get()->get<Rc<NodeLink>>().clone()));
}

auto CompositionContext::track_read(vui::state::ObservationBatch &observation, vui::state::NodeId id,
                                    Rc<vui::state::StoreObservationLease> lease, vui::state::Version version)
    -> ComposeResult<empty> {
    for (auto &entry : draft_.reads)
        if (entry.watch->id == id) {
            if (!version)
                entry.version = 0;
            if (lease)
                entry.lease = rstd::move(lease);
            return Ok(empty {});
        }
    for (const auto &entry : draft_.scope->reads)
        if (entry.watch->id == id) {
            draft_.reads.push({ rstd::move(lease), entry.watch.clone(), version });
            return Ok(empty {});
        }

    auto scope = draft_.scope.downgrade();
    auto signal = build_.signal.downgrade();
    auto table = build_.slots.downgrade();
    auto watch = make_composition_rc<DependencyWatch>(id);
    auto watched = observation.watch(id, [scope, signal, table, weak = watch.downgrade()](vui::state::Invalidation change) {
        auto receiver = scope.upgrade();
        auto owner = signal.upgrade();
        if (receiver.is_some() && receiver->get()->alive && owner.is_some() && !owner->get()->closed) {
            if (auto slots = table.upgrade()) {
                auto dependency = change.computed && change.reason == vui::state::InvalidationReason::Changed
                                      ? weak.upgrade()
                                      : None<Rc<DependencyWatch>>();
                slots->get()->invalidate(*receiver->get(), dependency ? ScopeInvalidation::Computed : ScopeInvalidation::Observed);
                if (dependency)
                    dependency->get()->invalidated = receiver->get()->invalidation;
            }
            if (!receiver->get()->precomposed)
                owner->get()->invalidate();
        }
    });
    if (watched.is_err())
        return Err(state_error(watched.unwrap_err()));
    watch.get()->subscription = watched.unwrap();
    draft_.reads.push({ rstd::move(lease), rstd::move(watch), version });
    return Ok(empty {});
}

auto CompositionContext::invoke(CallIdentity identity, rstd::any::TypeId type, source_location source,
                                Invocation invocation) -> Element {
    if (build_.evaluated_calls.len() >= usize(65536))
        fail(ComposeError(ComposeStage::Limit), source);
    Rc<ScopeState> scope;
    for (const auto &entry : draft_.scope->calls)
        if (entry.type == type && entry.identity.occurrence == identity.occurrence && entry.identity.same_group(identity)) {
            if (auto candidate = entry.scope.upgrade(); candidate && candidate->get()->alive)
                scope = candidate.unwrap();
            break;
        }
    if (!scope)
        scope = make_composition_rc<ScopeState>();
    draft_.calls.push({ CallIdentity(identity), type, scope.downgrade() });

    auto data = make_composition_rc<ElementData>();
    data.get()->kind = ElementKind::Component;
    data.get()->identity = Some(rstd::move(identity));
    data.get()->component_type = type;
    data.get()->source = source;
    data.get()->evaluation = build_.evaluation;
    auto reason = RecomposeReason::None;
    if (build_.tracing()) {
        reason = invalidation_reason(*scope);
        if (scope->instance.expired())
            reason = reason | RecomposeReason::NewScope;
    }
    if (invocation.comparable) {
        data.get()->parameters = invocation.parameters(invocation.arguments);
        if (auto previous = scope->instance.upgrade(); previous && previous->get()->output &&
                                                       element_data((*previous)->element).parameters &&
                                                       (!scope->dirty || (!build_.speculative && !draft_.precompose &&
                                                                          scope->can_validate()))) {
            if (environment_.changed(scope->local_reads.as_slice())) {
                reason = reason | RecomposeReason::LocalsChanged;
            } else {
                ++build_.comparisons;
                const auto &old = element_data((*previous)->element);
                const bool equal = data->parameters->type() == old.parameters->type() && data->parameters->equal(*old.parameters);
                if (equal && (!scope->dirty || build_.validate_reads(*scope))) {
                    const auto validated = scope->dirty ? scope->invalidation : Serial {};
                    ++build_.skipped;
                    build_.trace_scope(*scope.get(), source, RecomposeActivity::Skipped, reason, false, data.get());
                    data.get()->children.push(Element(*(*previous)->output));
                    data.get()->evaluated_call = build_.evaluated_calls.len();
                    build_.evaluated_calls.push({ None(), rstd::move(scope), validated });
                    return ElementAccess::make(rstd::move(data));
                }
                if (!equal)
                    reason = reason | RecomposeReason::ParametersChanged;
            }
        }
    }
    auto staged = CompositionBox<ScopeDraft>::make_in(composition_allocator(), scope);
    const SavedPathFrame frame { saved_.path, data.get(), usize() };
    auto saved = saved_;
    if (saved.item)
        saved.path = &frame;
    CompositionContext context(build_, *staged, source, environment_, saved);
    compiler::Activation activation(context);
    ++build_.evaluations;
    build_.trace_scope(*scope.get(), source, RecomposeActivity::Evaluated, reason, false, data.get());
    auto output = [&] {
        try {
            return invocation.evaluate(invocation.arguments);
        } catch (ComposeError &error) {
            if (!error.source.line())
                error.source = source;
            throw;
        }
    }();
    if (!staged->reads.is_empty() || !staged->local_reads.is_empty()) {
        auto parameters = data->parameters ? data->parameters.clone() : invocation.parameters(invocation.arguments);
        staged->restart = invocation.restart(invocation.arguments, rstd::move(parameters));
    }
    data.get()->evaluated_call = build_.evaluated_calls.len();
    data.get()->children.push(rstd::move(output));
    build_.evaluated_calls.push({ Some(rstd::move(staged)) });
    return ElementAccess::make(rstd::move(data));
}

void CompositionRuntime::cleanup(const Rc<ComposeInstance> &instance, const ComposeBuild *retained) {
    if (retained && retained->retains(instance))
        return;
    auto value = instance.clone();
    for (auto &child : value.get()->children)
        cleanup(child, retained);
    if (value->detached_children)
        for (const auto &child : (*value->detached_children)->slots)
            cleanup(child, retained);
    for (usize i = value->attached.len(); i > usize(); --i)
        value.get()->attached[i - usize(1)].get()->close();
    value.get()->attached.clear();
    if (value->scope && (!retained || !retained->retains_call_scope(value->scope.get()))) {
        auto &scope = *value.get()->scope.get();
        scope.alive = false;
        for (usize i = scope.effects.len(); i > usize(); --i)
            scope.effects[i - usize(1)].get()->lease = None();
        for (auto &slot : scope.memories)
            slot.get()->alive = false;
        scope.effects.clear();
        scope.reads.clear();
        scope.local_reads.clear();
        scope.saved_slots.clear();
        scope.memories.clear();
        scope.calls.clear();
        scope.observers.clear();
        scope.restart.reset();
    }
    for (usize i = value->mounts.len(); i > usize(); --i)
        value.get()->mounts[i - usize(1)].get()->lease = None();
    value.get()->mounts.clear();
    value.get()->native.clear();
    value.get()->saved_activation.reset();
    value.get()->saved_preview.reset();
}

void CompositionRuntime::invalidate_links(const Rc<ComposeInstance> &instance, const ComposeBuild *retained) {
    if (retained && retained->retains(instance))
        return;
    auto value = instance.clone();
    value.get()->link.get()->active = false;
    value.get()->link.get()->alive = false;
    if (element_data(value->element).reference.is_some()) {
        auto link = element_data(value->element).reference->link();
        if (!link->active || value->id == Some(link->id)) {
            link.get()->active = false;
            link.get()->alive = false;
        }
    }
    for (const auto &child : value->children)
        invalidate_links(child, retained);
    if (value->detached_children)
        for (const auto &child : (*value->detached_children)->slots)
            invalidate_links(child, retained);
}

auto CompositionRuntime::Resolution::validate() const -> ComposeResult<empty> {
    auto iter = references.iter();
    while (auto entry = iter.next()) {
        auto key = *entry->template get<0>();
        auto anchor = *entry->template get<1>();
        auto owner = build.slots->reference(key);
        if (owner && owner->anchor != anchor && !released.contains_key(key) && !build.discards(*owner))
            return Err(ComposeError(ComposeStage::Key));
    }
    return Ok(empty {});
}

void CompositionRuntime::Resolution::release(SlotTable &slots) const {
    auto iter = released.values();
    while (auto entry = iter.next())
        slots.release_reference(***entry);
}

auto CompositionRuntime::resolve(ComposeDraft &draft, const UiDocument::PreparedEdit &prepared, Resolution &resolution)
    -> ComposeResult<empty> {
    if (draft.reused)
        return Ok(empty {});
    if (!draft.sparse)
        resolution.old_elements.push(Element(draft.instance->element));
    if (draft.scope.is_some())
        ++resolution.scopes;
    if (draft.node.is_some())
        draft.resolved = Some(prepared.id(*draft.node));
    if (!draft.roots_unchanged && draft.resolved.is_none() && !draft.instance->id)
        for (auto root : draft.roots)
            draft.resolved_roots.push(root.prepared ? prepared.id(*root.prepared) : *root.existing);
    if (!draft.overlays_unchanged)
        for (auto root : draft.overlays)
            draft.resolved_overlays.push(root.prepared ? prepared.id(*root.prepared) : *root.existing);
    const auto &old = element_data(draft.instance->element).reference;
    const auto &next = element_data(draft.element).reference;
    if (!draft.sparse && old && (!next || old->link().get() != next->link().get()))
        resolution.released.insert(SlotTable::reference_key(old->link().get()), draft.instance.get());
    if (!draft.sparse && next) {
        auto link = element_data(draft.element).reference->link();
        const auto key = SlotTable::reference_key(link.get());
        if (resolution.references.insert(key, draft.instance->anchor).is_some())
            return Err(ComposeError(ComposeStage::Key));
        bool relocating = false;
        if (link->active && draft.instance->id != Some(link->id)) {
            // Discarded composition roots are destroyed after publication, outside the document edit.
            const auto *owner = resolution.build.slots->reference(key);
            relocating = owner && owner->id == Some(link->id) && resolution.build.discards(*owner);
            for (auto id : prepared.retired())
                relocating |= id == link->id;
        }
        if (!link->alive || (link->active && draft.instance->id != Some(link->id) && !relocating)) {
            auto error = ComposeError(ComposeStage::Closed);
            error.operation = String::make(link->alive ? "node_ref_already_mounted"_str : "node_ref_closed"_str);
            error.source = element_data(draft.element).source;
            if (element_data(draft.element).sibling_key())
                error.path = element_data(draft.element).sibling_key()->label();
            return Err(rstd::move(error));
        }
    }
    for (auto &child : draft.children) {
        auto result = resolve(*child.get(), prepared, resolution);
        if (result.is_err())
            return result;
    }
    return Ok(empty {});
}

static auto refresh_subtree(ComposeInstance &group) -> bool {
    const auto &data = element_data(group.element);
    Vec<usize> movable_children;
    MemoryVector<LocalRead> reads { composition_allocator() };
    const auto append = [&](const LocalRead &read) {
        for (const auto &prior : reads)
            if (prior.fallback.identity() == read.fallback.identity() && prior.value.same_value(read.value))
                return;
        reads.push(LocalRead(read));
    };
    if (!data.precompose && group.layout_locale)
        append(*group.layout_locale);
    if (!data.precompose && group.scope)
        for (const auto &read : group.scope->local_reads)
            append(read);
    if (!data.precompose) {
        const auto collect_locals = [&](const auto &self, const AttachedBehaviorSlot &slot) -> void {
            for (const auto &entry : slot.locals)
                append(entry.read);
            for (const auto &delegate : slot.delegates)
                self(self, *delegate);
        };
        for (const auto &slot : group.attached)
            collect_locals(collect_locals, *slot);
    }
    for (usize i {}; i < group.children.len(); ++i) {
        const auto &child = group.children[i];
        if (child->has_movable())
            movable_children.push(usize(i));
        if (!data.precompose)
            for (const auto &read : child->inherited_reads) {
                bool provided {};
                for (const auto &binding : data.locals)
                    provided |= binding.identity() == read.fallback.identity() && binding.same_value(read.value);
                if (!provided)
                    append(read);
            }
    }
    bool changed = group.movable_children.is_empty() != movable_children.is_empty() ||
                   group.inherited_reads.len() != reads.len();
    if (!changed)
        for (usize i {}; i < reads.len(); ++i)
            if (!reads[i].value.same_value(group.inherited_reads[i].value)) {
                changed = true;
                break;
            }
    group.movable_children = rstd::move(movable_children);
    group.inherited_reads = rstd::move(reads);
    return changed;
}

void SlotTable::refresh_parents(Serial anchor) {
    while (auto entry = groups_.get(anchor)) {
        auto &group = ***entry;
        if (!refresh_subtree(group))
            break;
        anchor = group.parent;
    }
}

auto CompositionRuntime::commit(ComposeDraft &draft, MemoryVector<OldScope> &old, Serial parent, usize position,
                                UiCollectTrace *trace, bool speculative, const rstd::source_location *component) -> bool {
    auto &instance = *draft.instance.get();
    auto &slots = *slots_.get();
    if (draft.reused) {
        slots.place(draft.instance, parent, position);
        return false;
    }
    if (trace && element_data(draft.element).kind == ElementKind::Component)
        component = &element_data(draft.element).source;
    if (draft.sparse) {
        bool changed {};
        for (auto &child : draft.children) {
            auto &next = *child.get();
            changed |= commit(next, old, instance.anchor, next.position, trace, speculative, component);
            if (!draft.replaces_children) {
                changed |= instance.children[next.position].get() != next.instance.get();
                instance.children[next.position] = next.instance.clone();
            }
        }
        if (draft.replaces_children) {
            changed = true;
            instance.children = rstd::move(draft.committed_children);
            instance.subcompose_index = rstd::move(draft.subcompose_index);
            for (usize i {}; i < instance.children.len(); ++i)
                instance.children[i].get()->position = i;
        }
        if (!draft.roots_unchanged)
            instance.roots = rstd::move(draft.resolved_roots);
        if (!draft.overlays_unchanged)
            instance.overlays = rstd::move(draft.resolved_overlays);
        return changed && refresh_subtree(instance);
    }
    if (draft.promoted && instance.detached_parent) {
        if (auto *owner = slots.mutable_group(instance.detached_parent); owner && owner->detached_children)
            (*owner->detached_children)->slots.retain([&](const auto &child) {
                return child.get() != &instance;
            });
        instance.detached_parent = 0;
    }
    if (draft.detached_environment) {
        if (!instance.detached_children)
            instance.detached_children = Some(CompositionBox<DetachedChildStore>::make_in(composition_allocator()));
        instance.detached_children->get()->environment = draft.detached_environment.unwrap();
    }
    instance.layout_subcompose_environment = rstd::move(draft.layout_subcompose_environment);
    if (instance.subcompose_index &&
        (!draft.subcompose_slots || &element_data(draft.element) != &element_data(instance.element)))
        slots.subcompositions_.remove(instance.anchor);
    instance.subcompose_index = rstd::move(draft.subcompose_index);
    if (speculative && element_data(draft.element).precompose)
        instance.saved_preview = draft.saved_preview.clone();
    if (draft.scope.is_some()) {
        auto &scope = (**draft.scope).scope;
        old.push({ scope.clone(), rstd::move(scope.get()->memories), rstd::move(scope.get()->effects), rstd::move(scope.get()->reads) });
        scope.get()->memories = rstd::move((**draft.scope).memories);
        scope.get()->saved_slots = rstd::move((**draft.scope).saved_slots);
        scope.get()->effects = rstd::move((**draft.scope).effects);
        scope.get()->reads = rstd::move((**draft.scope).reads);
        scope.get()->settle((**draft.scope).invalidation);
        scope.get()->local_reads = rstd::move((**draft.scope).local_reads);
        scope.get()->calls = rstd::move((**draft.scope).calls);
        scope.get()->observers = rstd::move((**draft.scope).observers);
        scope.get()->instance = draft.instance.downgrade();
        scope.get()->restart = rstd::move((**draft.scope).restart);
        scope.get()->deferred_actions = rstd::move((**draft.scope).deferred_actions);
        instance.scope = scope.clone();
    } else if (draft.transferred_scope) {
        draft.transferred_scope.get()->instance = draft.instance.downgrade();
        instance.scope = rstd::move(draft.transferred_scope);
    }
    if (draft.validated)
        instance.scope.get()->settle(draft.validated);
    instance.detached = speculative;
    instance.native_active |= !speculative;
    instance.saveable_read_only = draft.saveable_read_only;
    if (instance.scope) {
        instance.scope.get()->precomposed = speculative || element_data(draft.element).precompose;
        for (auto &slot : instance.scope.get()->memories)
            slot.get()->committed = !instance.scope->precomposed;
        if (draft.precompose_failed)
            instance.scope.get()->dirty = true;
        if (draft.promoted)
            instance.scope.get()->deferred_actions.clear();
    }
    if (element_data(instance.element).reference.is_some()) {
        auto old_link = element_data(instance.element).reference->link();
        auto next_link =
            element_data(draft.element).reference.is_some() ? element_data(draft.element).reference->link() : Rc<NodeLink> {};
        if (old_link.get() != next_link.get()) {
            old_link.get()->active = false;
            old_link.get()->alive = false;
        }
    }
    instance.element = draft.element;
    instance.layout_locale = rstd::move(draft.layout_locale);
    instance.rtl = draft.rtl;
    instance.native = rstd::move(draft.native);
    instance.attached.clear();
    for (auto &behavior : draft.attached) {
        behavior.slot.get()->delegates.clear();
        auto &chain = behavior.owner ? draft.attached[*behavior.owner].slot.get()->delegates : instance.attached;
        chain.push(behavior.slot.clone());
    }
    if (draft.output.is_some())
        instance.output = Some(Element(*draft.output));
    if (draft.fresh || draft.promoted)
        instance.mounts = rstd::move(draft.mounts);
    instance.owns_children = draft.owns_children;
    if (draft.resolved.is_some())
        instance.id = draft.resolved;
    if (trace && instance.id)
        trace->set_source(*instance.id, element_data(instance.element).source, component ? *component : rstd::source_location {});
    if (!speculative && instance.id.is_some()) {
        instance.link.get()->id = *instance.id;
        instance.link.get()->active = true;
    }
    if (!speculative && element_data(draft.element).reference.is_some() && instance.id.is_some()) {
        auto link = element_data(draft.element).reference->link();
        link.get()->id = *instance.id;
        link.get()->active = true;
    }
    for (auto &child : draft.children) {
        commit(*child.get(), old, instance.anchor, child->position, trace, speculative, component);
    }
    instance.children = rstd::move(draft.committed_children);
    for (usize i {}; i < instance.children.len(); ++i)
        slots.place(instance.children[i], instance.anchor, i);
    if (!draft.roots_unchanged)
        instance.roots = rstd::move(draft.resolved_roots);
    if (!draft.overlays_unchanged)
        instance.overlays = rstd::move(draft.resolved_overlays);
    slots.place(draft.instance, parent, position);
    // An inline call can be invalidated after deciding to skip, or before its draft is placed.
    if (instance.scope && instance.scope->dirty && !instance.scope->precomposed) {
        if (!slots.stamp(instance.anchor))
            slots.invalidate(instance);
    } else {
        slots.settle(instance.anchor, draft.invalidation);
    }
    return refresh_subtree(instance);
}

void CompositionRuntime::park(const Rc<ComposeInstance> &instance, const ComposeBuild &retained) {
    auto owner = instance.clone();
    auto &value = *owner.get();
    if (value.detached)
        return;
    value.children.retain([&](const auto &child) {
        if (retained.retains(child))
            return false;
        park(child, retained);
        return true;
    });
    for (usize i {}; i < value.children.len(); ++i)
        slots_.get()->place(value.children[i], value.anchor, i);
    const auto role = element_data(value.element).overlay;
    if (!value.id && role != OverlayRole::Portal) {
        value.roots.clear();
        for (const auto &child : value.children) {
            if (element_data(child->element).precompose)
                continue;
            if (child->id)
                value.roots.push(UiId(*child->id));
            else
                for (auto id : child->roots)
                    value.roots.push(rstd::move(id));
        }
    }
    if (role == OverlayRole::Portal || role == OverlayRole::None) {
        Vec<ComposeRoot> overlays;
        if (role == OverlayRole::Portal)
            for (const auto &child : value.children)
                ComposeBuild::committed_roots(*child, overlays);
        for (const auto &child : value.children)
            ComposeBuild::committed_overlays(*child, overlays);
        value.overlays.clear();
        for (auto root : overlays)
            value.overlays.push(UiId(*root.existing));
    }
    value.detached = true;
    if (value.subcompose_index)
        slots_.get()->subcompositions_.remove(value.anchor);
    slots_.get()->settle(value.anchor, slots_->stamp(value.anchor));
    value.saved_activation.reset();
    value.saved_preview.reset();
    for (usize i = value.attached.len(); i > usize(); --i)
        value.attached[i - usize(1)].get()->close();
    value.attached.clear();
    if (value.scope && !retained.retains_call_scope(value.scope.get())) {
        auto &scope = *value.scope.get();
        scope.alive = false;
        for (usize i = scope.effects.len(); i > usize(); --i)
            scope.effects[i - usize(1)].get()->lease = None();
        for (auto &memory : scope.memories)
            memory.get()->alive = false;
    }
    value.scope.reset();
    for (usize i = value.mounts.len(); i > usize(); --i) {
        auto &mount = *value.mounts[i - usize(1)].get();
        mount.lease = None();
        mount.attempted = false;
    }
    value.link.get()->active = false;
    if (element_data(value.element).reference) {
        auto link = element_data(value.element).reference->link();
        link.get()->active = false;
        link.get()->alive = false;
    }
    refresh_subtree(value);
}

void CompositionRuntime::prepare_native(ComposeDraft &draft, UiSession &session, UiCommitReport &report,
                                        usize &budget) {
    if (draft.reused || signal->closed)
        return;
    const auto &data = element_data(draft.element);
    if (data.precompose) {
        auto &instance = *draft.instance.get();
        if (data.retain_native || !instance.output || draft.precompose_failed)
            return;
        if (instance.children.is_empty()) {
            if (!draft.precompose_reserved) {
                if (budget == usize())
                    return;
                --budget;
            }
            ComposeBuild build(session, graph_.view(), signal, slots_, children_claim_, budget, weak_);
            build.speculative = true;
            stage_trace(build);
            auto output = apply_modifiers(*instance.output, data.modifiers.as_slice());
            if (output.is_err())
                return;
            auto content = output.unwrap();
            const SavedPathFrame path { nullptr, &element_data(content), usize() };
            const SavedScopeCursor saved { data.saved_item ? &data : nullptr, draft.saved_preview.get(), &path, draft.saveable_read_only };
            auto staged = build.reconcile(Element(content), {}, true, draft.precompose_environment, saved);
            if (staged.is_err())
                return;
            auto tree = staged.unwrap();
            if (!publish_detached(build, *tree.get(), instance.anchor, instance.children.len(), report))
                return;
            instance.children.push(tree->instance.clone());
            refresh_subtree(instance);
            prepare_native(*tree.get(), session, report, budget);
        }
        if (!data.premeasure)
            return;
        Vec<ComposeRoot> roots;
        for (const auto &child : instance.children)
            ComposeBuild::committed_roots(*child, roots);
        for (const auto &root : roots)
            if (root.existing)
                (void)session.document().premeasure_detached(*root.existing, *data.premeasure);
        return;
    }
    for (auto &child : draft.children)
        prepare_native(*child.get(), session, report, budget);
}

auto CompositionRuntime::publish_detached(ComposeBuild &build, ComposeDraft &tree, Serial parent, usize position,
                                          UiCommitReport &report) -> bool {
    if (!tree.overlays.is_empty())
        return false;
    auto &document = build.session.document();
    auto prepared = document.prepare(rstd::move(build.edit));
    if (prepared.is_err())
        return false;
    for (auto &prepare : build.preparers) {
        auto read = document.acquire_read();
        if (read.is_err())
            return false;
        auto guard = read.unwrap();
        if ((*prepare)(*prepared).is_err())
            return false;
    }
    Resolution resolution { build };
    if (resolve(tree, *prepared, resolution).is_err() || resolution.validate().is_err())
        return false;
    for (auto &observation : build.observations) {
        if (observation.batch.ready().is_err())
            return false;
        observation.batch.finish_reads();
    }
    auto published = document.publish(prepared.unwrap());
    if (published.is_err())
        return false;
    MemoryVector<OldScope> old { composition_allocator() };
    resolution.release(*slots_.get());
    commit(tree, old, parent, position, document.collect_trace(), true);
    for (auto &observation : build.observations)
        observation.batch.publish();
    report.created += published->created;
    report.revision = published->revision;
    signal.get()->committed_revision = report.revision;
    publish_trace(build, report.revision);
    return true;
}

auto CompositionRuntime::prepare_detached(UiSession &session, ComposeInstance &parent, Element child) -> bool {
    if (signal->closed || parent.detached || !parent.detached_children ||
        slots_->group(parent.anchor) != &parent || !element_data(child).key)
        return false;
    auto &store = *parent.detached_children->get();
    for (const auto &existing : store.slots)
        if (element_data(existing->element).key == element_data(child).key)
            return false;
    for (const auto &existing : parent.children)
        if (element_data(existing->element).key == element_data(child).key)
            return false;
    auto budget = usize(16);
    ComposeBuild build(session, graph_.view(), signal, slots_, children_claim_, budget, weak_);
    build.speculative = true;
    stage_trace(build);
    auto staged = build.reconcile(rstd::move(child), {}, true, store.environment);
    if (staged.is_err())
        return false;
    auto tree = staged.unwrap();
    auto report = UiCommitReport {};
    tree.get()->instance.get()->detached_parent = parent.anchor;
    if (!publish_detached(build, *tree.get(), parent.anchor, {}, report))
        return false;
    store.slots.push(tree->instance.clone());
    prepare_native(*tree.get(), session, report, budget);
    session.document().notify_edit_targets();
    return true;
}

void CompositionRuntime::cancel_detached(UiSession &session, ComposeInstance &parent, const Key &key) {
    if (signal->closed || !parent.detached_children || slots_->group(parent.anchor) != &parent)
        return;
    auto &staged = parent.detached_children->get()->slots;
    for (usize i {}; i < staged.len(); ++i) {
        const auto &existing = element_data(staged[i]->element).key;
        if (!existing || *existing != key)
            continue;
        auto child = staged.remove(i);
        slots_.get()->remove(child);
        Vec<UiId> roots;
        native_roots(*child, roots);
        cleanup(child);
        invalidate_links(child);
        for (auto id : roots)
            if (session.document().valid(id))
                (void)session.document().destroy(id, children_claim_.access());
        return;
    }
}

auto DetachedChildren::prepare(UiSession &session, Element child) const -> bool {
    auto runtime = runtime_.upgrade();
    auto parent = parent_.upgrade();
    return runtime && parent && runtime->get()->prepare_detached(session, *parent->get(), rstd::move(child));
}

auto CompositionRuntime::submit_slots(const ComposeInstance &parent, Vec<SubcomposeSlot> slots, CommitAction committed,
                                      [[maybe_unused]] LazyWindowCause cause)
    -> ComposeResult<empty> {
    if (signal->closed || !signal->lifetime.alive() || !parent.subcompose_index || parent.detached ||
        element_data(parent.element).precompose || slots_->group(parent.anchor) != &parent || !parent.id ||
        !signal->document->valid(*parent.id))
        return Err(ComposeError(ComposeStage::Closed));
#if LITO_FEAT_COMPOSE_STATISTICS
    if (auto value = statistics_.upgrade(); value && (*value)->active && !parent.layout_subcompose_environment) {
        const auto source = element_data(parent.element).source;
        if (auto previous = slots_->subcompositions_.get(parent.anchor))
            if (auto *row = value->get()->window(source, (**previous)->cause))
                ++row->replaced;
        if (auto *row = value->get()->window(source, cause))
            ++row->requested;
    }
#endif
    slots_.get()->subcompositions_.insert(
        parent.anchor,
        make_composition_rc<SlotTable::SubcomposeRequest>(
            SlotTable::SubcomposeRequest { rstd::move(slots), rstd::move(committed)
#if LITO_FEAT_COMPOSE_STATISTICS
                                                                  ,
                                           cause
#endif
            }));
    signal.get()->invalidate();
    return Ok(empty {});
}

auto SubcomposeSlots::identity(const Element &element) -> Option<Serial> {
    const auto &data = element_data(element);
    if (!data.key || data.key->named_ || data.identity || data.kind == ElementKind::Movable)
        return None();
    return Some(Serial(data.key->number_));
}

auto SubcomposeSlots::trace_enabled() const -> bool {
    auto runtime = runtime_.upgrade();
    return runtime && (*runtime)->trace_capacity_ != usize();
}

auto SubcomposeSlots::statistics_enabled() const -> bool {
#if LITO_FEAT_COMPOSE_STATISTICS
    if (auto runtime = runtime_.upgrade())
        if (auto statistics = (*runtime)->statistics_.upgrade())
            return (*statistics)->active;
#endif
    return false;
}

auto SubcomposeSlots::submit(Vec<SubcomposeSlot> slots, CommitAction committed, LazyWindowCause cause) const
    -> ComposeResult<empty> {
    auto runtime = runtime_.upgrade();
    auto parent = parent_.upgrade();
    if (!runtime || !parent)
        return Err(ComposeError(ComposeStage::Closed));
    return runtime->get()->submit_slots(*parent->get(), rstd::move(slots), rstd::move(committed), cause);
}

auto SubcomposeSlots::measure(UiSession &session, SubcompositionRequest request, Element child,
                              CommitAction committed) const -> Result<Option<LayoutSubcompositionDraft>, UiError> {
    auto runtime = runtime_.upgrade();
    auto host = parent_.upgrade();
    if (!runtime || !host)
        return Err(UiError::Cancelled);
    return runtime->get()->measure_slot(session, rstd::move(*host), request, rstd::move(child), rstd::move(committed));
}

auto CompositionRuntime::measure_slot(UiSession &session, Rc<ComposeInstance> host, SubcompositionRequest request,
                                      Element child, CommitAction committed)
    -> Result<Option<LayoutSubcompositionDraft>, UiError> {
    if (!session.accepting_layout_transaction() || signal->pending || host->detached || element_data(host->element).precompose ||
        slots_->group(host->anchor) != host.get() || host->id != Some(request.target) ||
        !host->layout_subcompose_environment)
        return Ok(None<LayoutSubcompositionDraft>());
    auto key = SubcomposeSlots::identity(child);
    if (!key)
        return Err(UiError::InvalidValue);
    if (!layout_round_) {
        if (session.layout_transaction_pending())
            return Ok(None<LayoutSubcompositionDraft>());
        auto staged = session.stage_layout_transaction([runtime = weak_, &session](bool commit) -> Result<empty, UiError> {
            if (auto owner = runtime.upgrade())
                return owner->get()->finish_layout_round(session, commit);
            return Err(UiError::Cancelled);
        });
        if (staged.is_err())
            return Err(staged.unwrap_err());
        layout_round_ = Some(Box<LayoutRound>::make(session, *this));
        stage_trace((*layout_round_)->build);
    }
    auto &build = (*layout_round_)->build;
    if (auto previous = build.layout_drafts_.get(host->anchor))
        return Ok(Some(LayoutSubcompositionDraft { (*previous)->request == request ? (*previous)->desired
                                                                                   : None<Size>() }));

    const auto &environment = *host->layout_subcompose_environment;
    Vec<const ComposeInstance *> path;
    const auto *saved_owner = host.get();
    while (saved_owner && !element_data(saved_owner->element).saved_item) {
        path.push(static_cast<const ComposeInstance *>(saved_owner));
        saved_owner = slots_->group(saved_owner->parent);
    }
    SavedScopeCursor saved;
    saved.read_only = host->saveable_read_only;
    Vec<SavedPathFrame> frames;
    if (saved_owner) {
        saved.item = &element_data(saved_owner->element);
        saved.restore = saved_owner->saved_preview.get();
        frames.reserve(path.len());
        while (auto next = path.pop()) {
            auto &group = **next;
            frames.push(SavedPathFrame { saved.path, &element_data(group.element), group.position });
            saved.path = &frames[frames.len() - usize(1)];
        }
    }
    auto tree = make_composition_rc<ComposeDraft>();
    auto &draft = *tree.get();
    draft.element = host->element;
    draft.instance = host.clone();
    draft.invalidation = slots_->stamp(host->anchor);
    draft.sparse = true;
    draft.replaces_children = true;
    draft.roots_unchanged = true;
    SlotTable::SubcomposeRequest change { {}, rstd::move(committed) };
    change.slots.push(SubcomposeSlot { *key, Some(rstd::move(child)) });
    Vec<ComposeRoot> roots, overlays;
    auto composed = [&] {
        // Compose records its own dependencies; keep the measure-phase write barrier active.
        struct ComposeReads final : vui::state::ReadObserver {
            auto observed(const vui::state::GraphView &, const vui::state::NodeId &, vui::state::Version)
                -> Option<vui::state::StateError> override { return None(); }
        } reads;
        vui::state::ReadTracking track(reads);
        build.layout_drafting = true;
        struct Guard {
            bool &active;
            ~Guard() { active = false; }
        } guard { build.layout_drafting };
        return build.replace_slots(draft, &change, false, environment, saved, roots, overlays);
    }();
    auto failed = [&](ComposeError error) -> Result<Option<LayoutSubcompositionDraft>, UiError> {
        auto code = error.ui.unwrap_or(UiError::InvalidValue);
        signal.get()->report(rstd::move(error));
        return Err(code == UiError::LayoutPending ? UiError::InvalidValue : code);
    };
    if (composed.is_err())
        return failed(composed.unwrap_err());

    const bool preview = overlays.is_empty();
    auto routed = build.route_children(draft, rstd::move(roots), rstd::move(overlays));
    if (routed.is_err())
        return failed(routed.unwrap_err());
    Option<Size> desired;
    if (preview) {
        const auto node = draft.node ? *draft.node : build.edit.existing(request.target);
        auto measured = session.document().measure_edit_content(build.edit, node, request.constraints);
        if (measured.is_ok())
            desired = Some(measured.unwrap());
    }
    build.actions.push(rstd::move(change.committed));
    build.layout_drafts_.insert(host->anchor, ComposeBuild::LayoutDraft { rstd::move(tree), request, desired });
    return Ok(Some(LayoutSubcompositionDraft { desired }));
}

auto CompositionRuntime::finish_layout_round(UiSession &session, bool commit) -> Result<empty, UiError> {
    auto round = rstd::exchange(layout_round_, None());
    if (!round || !commit || (*round)->build.layout_drafts_.is_empty())
        return Ok(empty {});
    if (signal->closed || (*round)->base != session.document().revision())
        return Err(UiError::StaleBase);
    if (signal->pending)
        return Ok(empty {});
    auto result = update_build(session, (*round)->build);
    if (result.is_ok() && !signal->published && signal->error)
        return Err(signal->error->ui ? *signal->error->ui : UiError::InvalidValue);
    return result;
}

void DetachedChildren::cancel(UiSession &session, const Key &key) const {
    auto runtime = runtime_.upgrade();
    auto parent = parent_.upgrade();
    if (runtime && parent)
        runtime->get()->cancel_detached(session, *parent->get(), key);
}

auto CompositionRuntime::publish_modifier_environment(const ComposeDraft &draft) -> ComposeResult<empty> {
    struct StagedLocal {
        Rc<AttachedBehaviorSlot> slot;
        usize index;
        Serial owner;
        LocalBinding value;
    };
    Vec<StagedLocal> changed;
    const auto collect = [&](const auto &self, const ComposeDraft &current) -> void {
        if (current.reused || element_data(current.element).precompose)
            return;
        for (const auto &behavior : current.attached) {
            const auto &slot = behavior.slot;
            for (usize i {}; i < slot->locals.len(); ++i) {
                const auto &read = slot->locals[i].read;
                const auto &next = current.modifier_environment.resolve(read.fallback);
                if (!read.value.same_value(next))
                    changed.push({ slot.clone(), i, current.instance->anchor, next });
            }
        }
        for (const auto &child : current.children)
            self(self, *child);
    };
    collect(collect, draft);
    if (changed.is_empty())
        return Ok(empty {});
    auto pending = graph_.begin_update();
    if (pending.is_err())
        return Err(state_error(pending.unwrap_err()));
    auto batch = pending.unwrap();
    for (const auto &entry : changed) {
        auto written = batch.set(entry.slot->locals[entry.index].source, entry.value.value_.clone());
        if (written.is_err())
            return Err(state_error(written.unwrap_err()));
    }
    auto committed = batch.commit();
    if (committed.is_err())
        return Err(state_error(committed.unwrap_err()));
    if (signal->closed)
        return Ok(empty {});
    for (auto &entry : changed)
        entry.slot.get()->locals[entry.index].read.value = rstd::move(entry.value);
    Serial previous {};
    for (const auto &entry : changed)
        if (previous != entry.owner) {
            slots_.get()->refresh_parents(entry.owner);
            previous = entry.owner;
        }
    return Ok(empty {});
}

void CompositionRuntime::activate(ComposeDraft &draft, CommittedContext &context) {
    if (draft.reused || element_data(draft.element).precompose || signal->closed)
        return;
    if (draft.sparse) {
        for (auto &child : draft.children)
            activate(*child.get(), context);
        return;
    }
    bool locals_bound {};
    for (usize index {}; index < draft.attached.len(); ++index) {
        if (signal->closed)
            return;
        const auto &behavior = draft.attached[index];
        if (behavior.owner && !draft.attached[*behavior.owner].slot->lease)
            continue;
        auto slot = behavior.slot.clone();
        auto registration_scope = context.session().input().registration_scope(slot->role.instance, slot.get()->input_group);
        BehaviorContext::MountedLocals mounted { draft.modifier_environment, graph_, slot.get()->locals, locals_bound };
        BehaviorContext attached(context.session(), draft.instance->link, slot->role, signal.downgrade());
        attached.mounted_locals_ = &mounted;
        auto report = [&](ComposeError error) {
            error.stage = ComposeStage::Effect;
            error.node = draft.instance->id;
            if (!error.source.line())
                error.source = element_data(draft.element).source;
            if (error.path.is_empty())
                error.path = rstd::format("modifier[{}]", index);
            signal.get()->report(rstd::move(error));
        };
        auto &node = *slot.get()->node.get();
        if (!slot->applied || !behavior.element->equivalent(*slot->applied.get())) {
            // An unsuccessful update may already have changed the receiver.
            slot.get()->applied.reset();
            auto updated = behavior.element->update(node, attached);
            if (updated.is_err()) {
                report(updated.unwrap_err());
                continue;
            }
            const bool automatic = slot->modifier && slot->modifier->alive() && node.should_auto_invalidate();
            auto invalidated = attached.apply_invalidation(automatic);
            if (invalidated.is_err()) {
                report(ComposeError(ComposeStage::Effect, Some(invalidated.unwrap_err())));
                continue;
            }
            slot.get()->applied = behavior.element.clone();
        }
        if (slot->attempted)
            continue;
        slot.get()->attempted = true;
        const bool delegated = behavior.owner.is_some();
        const auto bind_modifier = [&] {
            if (!node.modifier(delegated) || slot->modifier.is_some())
                return true;
            auto bound = node.bind_modifier(attached.document(), attached.target(), slot->role, delegated);
            if (bound.is_err()) {
                report(ComposeError(ComposeStage::Effect, Some(bound.unwrap_err())));
                return false;
            }
            slot.get()->modifier = Some(bound.unwrap());
            return true;
        };
        if (!delegated && !bind_modifier())
            continue;
        auto started = node.attach(attached);
        if (started.is_err()) {
            report(started.unwrap_err());
            continue;
        }
        if (delegated && !bind_modifier())
            continue;
        slot.get()->lease = Some(started.unwrap());
        if (delegated)
            node.enable_delegate_input();
        auto invalidated = attached.apply_invalidation();
        if (invalidated.is_err())
            report(ComposeError(ComposeStage::Effect, Some(invalidated.unwrap_err())));
    }
    if (locals_bound)
        slots_.get()->refresh_parents(draft.instance->anchor);
    if (draft.instance->id.is_some()) {
        auto &semantics = context.session().semantics();
        if (semantics.has_modifier_contributions(*draft.instance->id)) {
            Vec<NodeStateKey> semantics_order;
            for (const auto &behavior : draft.attached)
                semantics_order.push(NodeStateKey(behavior.slot->role));
            semantics.set_modifier_order(*draft.instance->id, semantics_order.as_slice());
        }

        Vec<NodeStateKey> order;
        auto append = [&](const auto &self, const AttachedBehaviorSlot &slot) -> void {
            // Delegates use the owner's coordinates, before the owner places its content.
            const bool layout = slot.node->layout();
            const bool bound = slot.modifier && slot.modifier->alive();
            if (bound && !layout)
                order.push(NodeStateKey(slot.role));
            for (const auto &delegate : slot.delegates)
                self(self, *delegate);
            if (bound && layout)
                order.push(NodeStateKey(slot.role));
        };
        for (const auto &slot : draft.instance->attached)
            append(append, *slot);
        if (!order.is_empty()) {
            auto ordered = context.session().document().set_modifier_order(*draft.instance->id, rstd::move(order));
            if (ordered.is_err()) {
                auto error = ComposeError(ComposeStage::Effect, Some(ordered.unwrap_err()));
                error.node = draft.instance->id;
                error.source = element_data(draft.element).source;
                signal.get()->report(rstd::move(error));
            }
        }
    }
    if ((draft.scope.is_some() || draft.promoted) && draft.instance->scope)
        for (auto &effect : draft.instance.get()->scope.get()->effects) {
            if (signal->closed)
                return;
            if (effect->attempted)
                continue;
            effect.get()->attempted = true;
            auto started = effect.get()->start.get()->invoke->operator()(context);
            if (started.is_ok())
                effect.get()->lease = Some(started.unwrap());
            else {
                auto error = started.unwrap_err();
                error.stage = ComposeStage::Effect;
                if (!error.source.line())
                    error.source = effect->start->source;
                if (error.path.is_empty())
                    error.path = effect->key.label();
                signal.get()->report(rstd::move(error));
            }
        }
    for (auto &mount : draft.instance.get()->mounts) {
        if (signal->closed)
            return;
        if (mount->attempted)
            continue;
        mount.get()->attempted = true;
        auto result = mount.get()->start.get()->invoke->operator()(context);
        if (result.is_ok())
            mount.get()->lease = Some(result.unwrap());
        else {
            auto error = result.unwrap_err();
            error.stage = ComposeStage::Effect;
            if (!error.source.line())
                error.source = mount->start->source;
            signal.get()->report(rstd::move(error));
        }
    }
    for (auto &child : draft.children)
        activate(*child.get(), context);
}

auto CompositionRuntime::locate(ComposeDraft &draft, UiNodeRef ref, ComposeError &error) -> bool {
    if (draft.node == Some(ref)) {
        error.source = element_data(draft.element).source;
        return true;
    }
    for (usize i {}; i < draft.children.len(); ++i) {
        auto &child = draft.children[i];
        if (locate(*child.get(), ref, error)) {
            const auto &key = element_data(child->element).sibling_key();
            auto label = key.is_some() ? key->label() : rstd::format("{}", child->position);
            error.path = rstd::format("{}/{}", label.as_str(), error.path.as_str());
            return true;
        }
    }
    return false;
}

auto CompositionRuntime::perform(UiSession &session, ComposeBuild &build) -> ComposeResult<CommitReport> {
    if (!session.document().valid(mount_)) {
        close(session);
        return Err(ComposeError(ComposeStage::External, Some(UiError::InvalidId)));
    }
    if (!content_)
        return Ok(CommitReport { session.document().revision(), attempt_ });
    auto &slots = *slots_.get();
    auto &root = slots.root;
    if (slots.validated_revision != session.document().revision() && !slots.validate_detached(session.document()))
        return Err(ComposeError(ComposeStage::External, Some(UiError::InvalidId)));
    build.index_invalidations();
    const bool force = !root || (root->scope->dirty && !root->scope->can_validate());
    auto content = [&]() -> Element {
        if (!force)
            return root->element;
        auto data = make_composition_rc<ElementData>();
        data.get()->kind = ElementKind::Component;
        data.get()->component_type = rstd::any::TypeId::of<RootTag>();
        data.get()->view = content_;
        data.get()->source = content_source_;
        data.get()->diagnostic_label = "WindowRoot";
        return ElementAccess::make(rstd::move(data));
    }();
    auto built = build.reconcile(rstd::move(content), root.clone(), force);
    if (built.is_err()) {
        auto error = built.unwrap_err();
        if (!error.source.line())
            error.source = content_source_;
        return Err(rstd::move(error));
    }
    auto draft = built.unwrap();
    if (!build.layout_drafts_.is_empty())
        return Err(ComposeError(ComposeStage::Prepare, Some(UiError::StaleBase)));
    Vec<ComposeRoot> overlays;
    ComposeBuild::append_overlays(*draft, overlays);
    if (!overlays.is_empty()) {
        auto error = ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue));
        error.operation = String::make("overlay portal requires an ancestor host in this composition"_str);
        error.source = content_source_;
        return Err(rstd::move(error));
    }
    for (auto &call : build.evaluated_calls)
        call.scope = None();
    auto moves = build.preserve_moves();
    if (moves.is_err())
        return Err(moves.unwrap_err());
    auto retired_roots = build.retired_roots();
    if (root ? !ComposeBuild::same_roots(*root, *draft) : !draft->roots.is_empty())
        build.children(build.edit.existing(mount_), draft->roots);
    auto prepared_result = session.document().prepare(rstd::move(build.edit));
    if (prepared_result.is_err()) {
        auto failure = prepared_result.unwrap_err();
        ComposeError error(ComposeStage::Prepare, Some(failure.code));
        error.source = content_source_;
        error.operation = String::make(ui_edit_operation_name(failure.operation));
        if (failure.node.is_some())
            locate(*draft.get(), *failure.node, error);
        return Err(rstd::move(error));
    }
    auto prepared = prepared_result.unwrap();
    for (auto &prepare : build.preparers) {
        auto reading = session.document().acquire_read();
        if (reading.is_err())
            return Err(ComposeError(ComposeStage::Prepare, Some(reading.unwrap_err())));
        auto guard = reading.unwrap();
        auto result = (*prepare)(prepared);
        if (result.is_err())
            return Err(result.unwrap_err());
    }
    Resolution resolution { build };
    auto resolved = resolve(*draft.get(), prepared, resolution);
    if (resolved.is_err())
        return Err(resolved.unwrap_err());
    auto references = resolution.validate();
    if (references.is_err())
        return Err(references.unwrap_err());
    EventRouter::BehaviorEdit behaviors;
    for (auto &prepare : build.behaviors) {
        auto result = (*prepare)(session.input(), behaviors, prepared);
        if (result.is_err()) {
            ComposeError error(ComposeStage::Input);
            error.input = Some(result.unwrap_err());
            return Err(rstd::move(error));
        }
    }
    auto saved_items = build.stage_saved_items(*draft.get());
    if (saved_items.is_err())
        return Err(saved_items.unwrap_err());
    for (auto &observation : build.observations) {
        auto ready = observation.batch.ready();
        if (ready.is_err())
            return Err(state_error(ready.unwrap_err()));
        observation.batch.finish_reads();
    }
    MemoryVector<OldScope> old { composition_allocator() };
    old.reserve(resolution.scopes);
    auto published = session.document().publish(rstd::move(prepared));
    if (published.is_err())
        return Err(ComposeError(ComposeStage::Publish, Some(published.unwrap_err())));
    auto report = published.unwrap();
    signal.get()->published = true;
    signal.get()->committed_revision = report.revision;
    slots.validated_revision = report.revision;
    build.apply_saved_items(*draft.get());
    resolution.release(slots);
    for (const auto &instance : build.retired)
        slots.remove(instance, &build);
    commit(*draft.get(), old, {}, {}, session.document().collect_trace());
    root = draft.get()->instance.clone();
    for (auto &claim : build.claims)
        claim.identity.get()->owner = signal.downgrade();
    for (auto &observation : build.observations)
        observation.batch.publish();
    build.observations.clear();
    publish_trace(build, report.revision);
    auto input_published = session.input().publish_behaviors(rstd::move(behaviors));
    if (input_published.is_err()) {
        ComposeError error(ComposeStage::Input);
        error.input = Some(input_published.unwrap_err());
        signal.get()->report(rstd::move(error));
    }
    for (usize i = build.retired_behaviors.len(); i > usize(); --i)
        build.retired_behaviors[i - usize(1)].get()->close();
    build.retired_behaviors.clear();
    auto cancelled = session.input().cancel_detached();
    if (cancelled.is_err()) {
        ComposeError error(ComposeStage::Input);
        error.input = Some(cancelled.unwrap_err());
        signal.get()->report(rstd::move(error));
    }
    for (auto &instance : build.retired)
        cleanup(instance, &build);
    for (auto &instance : build.parked)
        if (!build.retains(instance)) {
            park(instance, build);
            slots.refresh_parents(instance->parent);
        }
    for (usize i = old.len(); i > usize(); --i) {
        auto &entry = old[i - usize(1)];
        for (usize i = entry.effects.len(); i > usize(); --i) {
            auto slot = entry.effects[i - usize(1)].clone();
            bool retained {};
            for (const auto &current : entry.scope->effects)
                retained |= current.get() == slot.get();
            if (!retained)
                slot.get()->lease = None();
        }
        for (auto &slot : entry.memories) {
            bool retained {};
            for (const auto &current : entry.scope->memories)
                retained |= current.get() == slot.get();
            if (!retained)
                slot.get()->alive = false;
        }
    }
    old.clear();
    for (auto &instance : build.retired)
        invalidate_links(instance, &build);
    for (auto id : report.retired) {
        bool present {};
        for (auto previous : retired_roots)
            present |= previous == id;
        if (!present)
            retired_roots.push(UiId(id));
    }
    Vec<UiId> removed;
    for (auto id : retired_roots) {
        bool nested {};
        for (auto other : retired_roots)
            if (id != other && session.document().valid(other)) {
                auto descendant = session.document().is_descendant(other, id);
                nested |= descendant.is_ok() && descendant.unwrap();
            }
        if (!nested)
            removed.push(UiId(id));
    }
    for (auto id : removed)
        if (session.document().valid(id))
            session.document().destroy(id, children_claim_.access()).unwrap();
    resolution.old_elements.clear();
    report.retirement = None();
    prepare_native(*draft.get(), session, report, build.precompose_budget);
    session.document().notify_edit_targets();
    auto mounted_environment = publish_modifier_environment(*draft);
    if (mounted_environment.is_err())
        signal.get()->report(mounted_environment.unwrap_err());
    CommittedContext context(session);
    for (auto &action : build.actions) {
        if (signal->closed)
            break;
        auto applied = (*action)(context);
        if (applied.is_err())
            signal.get()->report(applied.unwrap_err());
    }
    activate(*draft.get(), context);
    return Ok(CommitReport { report.revision, attempt_, build.evaluations, report.created, report.updated, removed.len(), build.comparisons, build.skipped, build.nodes + build.skipped_groups });
}

auto CompositionRuntime::update(UiSession &session) -> Result<empty, UiError> {
    auto precompose_budget = usize(16);
    ComposeBuild build(session, graph_.view(), signal, slots_, children_claim_, precompose_budget, weak_);
    stage_trace(build);
    return update_build(session, build);
}

auto CompositionRuntime::update_build(UiSession &session, ComposeBuild &build) -> Result<empty, UiError> {
    signal.get()->pending = false;
    signal.get()->error = None();
    ++attempt_;
    signal.get()->published = false;
    signal.get()->attempt = attempt_;
#if LITO_FEAT_COMPOSE_STATISTICS
    auto statistics = statistics_.upgrade();
    if (statistics && (*statistics)->active)
        ++statistics->get()->transactions.started;
#endif
    auto result = perform(session, build);
#if LITO_FEAT_COMPOSE_STATISTICS
    if (statistics && (*statistics)->active) {
        if (signal->published)
            ++statistics->get()->transactions.committed;
        else if (result.is_err())
            ++statistics->get()->transactions.failed;
    }
#endif
    if (result.is_ok())
        last_ = Some(result.unwrap());
    else {
        auto error = result.unwrap_err();
        if (error.stage == ComposeStage::External)
            close(session);
        signal.get()->report(rstd::move(error));
    }
    return Ok(empty {});
}

auto Composition::start_statistics([[maybe_unused]] StatisticsOptions options) -> Option<StatisticsSession> {
#if LITO_FEAT_COMPOSE_STATISTICS
    if (runtime_ && !runtime_->signal->closed) {
        if (auto previous = runtime_->statistics_.upgrade(); previous && (*previous)->active)
            return None();
        auto state = make_composition_rc<detail::StatisticsState>(options);
        runtime_.get()->statistics_ = state.downgrade();
        return Some(StatisticsSession(rstd::move(state)));
    }
#endif
    return None();
}

void CompositionRuntime::retry_effects() {
    auto retry_modifier = [&](const auto &self, AttachedBehaviorSlot &slot, ComposeInstance &owner) -> void {
        if (!slot.applied || (slot.attempted && slot.lease.is_none())) {
            if (slot.lease.is_none())
                slot.attempted = false;
            slots_.get()->invalidate(owner);
        }
        for (auto &delegate : slot.delegates)
            self(self, *delegate.get(), owner);
    };
    auto retry = [&](auto &&self, ComposeInstance &instance) -> void {
        if (instance.scope)
            for (auto &slot : instance.scope.get()->effects)
                if (slot->attempted && slot->lease.is_none()) {
                    slot.get()->attempted = false;
                    slots_.get()->invalidate(*instance.scope.get(), ScopeInvalidation::Explicit);
                }
        for (auto &slot : instance.mounts)
            if (slot->attempted && slot->lease.is_none()) {
                slot.get()->attempted = false;
                slots_.get()->invalidate(instance);
            }
        for (auto &slot : instance.attached)
            retry_modifier(retry_modifier, *slot.get(), instance);
        for (auto &child : instance.children)
            self(self, *child.get());
    };
    if (slots_->root)
        retry(retry, *slots_.get()->root.get());
    signal.get()->invalidate();
}

void CompositionRuntime::close(UiSession &session) {
    signal.get()->close();
    signal.get()->pending = false;
    auto root = rstd::exchange(slots_.get()->root, {});
    slots_.get()->clear();
    if (root) {
        Vec<UiId> nodes;
        native_roots(*root, nodes);
        for (auto id : nodes)
            if (session.document().valid(id))
                session.input().cancel_subtree(id);
        cleanup(root);
        invalidate_links(root);
        for (auto id : nodes)
            if (session.document().valid(id))
                session.document().destroy(id, children_claim_.access());
    }
    graph_.close();
    content_ = {};
    children_claim_.release();
}

auto CompositionRuntime::last_result() const -> Option<ComposeResult<CommitReport>> {
    if (signal->error.is_some())
        return Some(ComposeResult<CommitReport>(Err(ComposeError(*signal->error))));
    if (last_.is_some())
        return Some(ComposeResult<CommitReport>(Ok(*last_)));
    return None();
}

auto Composition::create(UiSession &session, UiId mount) -> ComposeResult<Composition> {
    auto &document = session.document();
    if (!document.valid(mount))
        return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidId)));
    auto claim = document.claim_children(mount);
    if (claim.is_err())
        return Err(ComposeError(ComposeStage::Prepare, Some(claim.unwrap_err())));
    auto runtime = make_composition_rc<CompositionRuntime>(document, mount, claim.unwrap());
    runtime.get()->weak_ = runtime.downgrade();
    auto registered = session.updates().bind(runtime);
    if (registered.is_err())
        return Err(ComposeError(ComposeStage::Prepare, Some(registered.unwrap_err())));
    return Ok(Composition(rstd::move(runtime), registered.unwrap()));
}

auto Composition::set_content(Element value, rstd::source_location source) -> ComposeResult<empty> {
    return set_content([value = rstd::move(value)](CompositionContext &) {
        return Element(value);
    },
                       source);
}

auto compatible(const ElementData &a, const ElementData &b) -> bool {
    if (a.kind != b.kind)
        return false;
    if (a.has_item_identity() || b.has_item_identity()) {
        if (a.key != b.key || a.identity.is_some() != b.identity.is_some() ||
            (a.identity && !a.identity->same_group(*b.identity)))
            return false;
    }
    if ((a.overlay == OverlayRole::Portal) != (b.overlay == OverlayRole::Portal))
        return false;
    if (a.precompose && !b.precompose && !a.retain_native)
        return false;
    if (!a.retain_native && !b.retain_native &&
        (a.saved_item.is_some() != b.saved_item.is_some() || (a.saved_item && !a.saved_item->same(*b.saved_item))))
        return false;
    if (a.kind == ElementKind::Native)
        return a.layout == b.layout;
    if (a.kind == ElementKind::Component || a.kind == ElementKind::Observer)
        return a.component_type == b.component_type && a.dynamic_type == b.dynamic_type;
    if (a.kind == ElementKind::Custom)
        return a.adapter->type == b.adapter->type;
    if (a.kind == ElementKind::Movable)
        return a.movable.get() == b.movable.get();
    return true;
}

auto same_identity(const ElementData &a, const ElementData &b) -> bool {
    if (a.has_item_identity() || b.has_item_identity()) {
        if (a.sibling_key() || b.sibling_key())
            return a.sibling_key() == b.sibling_key();
        return a.has_item_identity() && b.has_item_identity() &&
               a.item->identity->same_group(*b.item->identity) && a.item->identity->occurrence == b.item->identity->occurrence;
    }
    if (a.kind == ElementKind::Movable || b.kind == ElementKind::Movable)
        return a.kind == b.kind && a.movable.get() == b.movable.get();
    if (a.identity.is_some() != b.identity.is_some() || a.key.is_some() != b.key.is_some())
        return false;
    if (a.identity.is_some() && !a.identity->same_group(*b.identity))
        return false;
    if (a.key.is_some())
        return *a.key == *b.key;
    return a.identity.is_some() && a.identity->occurrence == b.identity->occurrence;
}

static auto sibling_label(const ElementData &child, usize position) -> String {
    const auto &key = child.sibling_key();
    const auto &identity = child.sibling_identity();
    if (key && identity && child.item)
        return rstd::format("{}@{}", key->label().as_str(), identity->site);
    if (key)
        return key->label();
    if (identity)
        return rstd::format("{}#{}", identity->site, identity->occurrence);
    return rstd::format("{}", position);
}

auto ComposeBuild::reconcile_children(ComposeDraft &draft, const Vec<usize> &positions,
                                      CompositionEnvironment environment, SavedScopeCursor saved)
    -> ComposeResult<empty> {
    const auto &instance = *draft.instance;
    bool changed_roots {}, changed_overlays {};
    for (auto i : positions) {
        const auto &previous = instance.children[i];
        const auto &child = element_data(previous->element);
        const SavedPathFrame child_path { saved.path, &child, i };
        auto child_scope = saved;
        if (child_scope.item)
            child_scope.path = &child_path;
        auto built = reconcile(previous->element, previous.clone(), false, environment, child_scope);
        if (built.is_err()) {
            auto error = built.unwrap_err();
            if (!error.source.line())
                error.source = child.source;
            auto label = sibling_label(child, i);
            error.path = rstd::format("{}/{}", label.as_str(), error.path.as_str());
            return Err(rstd::move(error));
        }
        auto next = built.unwrap();
        next.get()->position = i;
        changed_roots |= !same_roots(*previous, *next);
        if (!next->overlays_unchanged) {
            changed_overlays |= previous->overlays.len() != next->overlays.len();
            if (!changed_overlays)
                for (usize index {}; index < previous->overlays.len(); ++index)
                    changed_overlays |= next->overlays[index].existing != Some(previous->overlays[index]);
        }
        draft.children.push(rstd::move(next));
    }
    draft.roots_unchanged = true;
    draft.overlays_unchanged = true;
    if (!changed_roots && !changed_overlays)
        return Ok(empty {});
    Vec<ComposeRoot> roots, overlays;
    usize next {};
    for (usize i {}; i < instance.children.len(); ++i) {
        if (next < draft.children.len() && draft.children[next]->position == i) {
            const auto &child = *draft.children[next++];
            append_roots(child, roots);
            append_overlays(child, overlays);
        } else {
            committed_roots(*instance.children[i], roots);
            committed_overlays(*instance.children[i], overlays);
        }
    }
    return route_children(draft, rstd::move(roots), rstd::move(overlays));
}

auto ComposeBuild::replace_children(ComposeDraft &draft, const Vec<Element> &children, bool force,
                                    const CompositionEnvironment &environment, SavedScopeCursor saved,
                                    Vec<ComposeRoot> &descendants, Vec<ComposeRoot> &overlays) -> ComposeResult<empty> {
    Vec<bool> used;
    for (usize i {}; i < draft.instance->children.len(); ++i)
        used.push(false);
    for (usize i {}; i < children.len(); ++i) {
        const auto &child = element_data(children[i]);
        if (identified(child))
            for (usize j {}; j < i; ++j)
                if (same_identity(child, element_data(children[j]))) {
                    auto error = ComposeError(ComposeStage::Key);
                    error.operation = String::make("duplicate sibling identity"_str);
                    error.source = child.source;
                    error.path = sibling_label(child, i);
                    return Err(rstd::move(error));
                }
        Rc<ComposeInstance> old;
        for (usize j {}; j < draft.instance->children.len(); ++j) {
            if (used[j])
                continue;
            const auto &candidate = element_data(draft.instance->children[j]->element);
            bool match = identified(child) ? same_identity(child, candidate) : !identified(candidate) && i == j;
            if (match) {
                old = draft.instance->children[j].clone();
                used[j] = true;
                break;
            }
        }
        auto staged = stage_child(draft, children[i], rstd::move(old), i, force, false, environment, saved, descendants, overlays);
        if (staged.is_err())
            return staged;
    }
    for (usize i {}; i < used.len(); ++i)
        if (!used[i])
            retire(draft.instance->children[i].clone());
    return Ok(empty {});
}

auto ComposeBuild::replace_slots(ComposeDraft &draft, const SlotTable::SubcomposeRequest *request,
                                 bool force, const CompositionEnvironment &environment,
                                 SavedScopeCursor saved, Vec<ComposeRoot> &descendants, Vec<ComposeRoot> &overlays)
    -> ComposeResult<empty> {
    const auto &instance = *draft.instance;
    const auto &committed = instance.subcompose_index;
    auto seeds = rstd::move(draft.slot_seeds);
    const auto *declarations = request ? &request->slots : seeds ? &*seeds
                                                                 : nullptr;
    const auto count = declarations ? declarations->len() : instance.children.len();
    auto next = CompositionBox<SubcomposeIndex>::make_in(composition_allocator(),
                                                         SubcomposeIndex::with_capacity_in(count, composition_allocator()));
    draft.committed_children.reserve(count);
    const auto recycle_parked = [&](const auto &self, const ComposeInstance &item) -> void {
        if (element_data(item.element).retain_native) {
            Vec<ComposeRoot> roots;
            for (const auto &child : item.children) {
                committed_roots(*child, roots);
                for (auto root : roots)
                    if (root.existing)
                        edit.recycle_detached(*root.existing);
                roots.clear();
                committed_overlays(*child, roots);
                for (auto root : roots)
                    if (root.existing)
                        edit.recycle_detached(*root.existing, false);
                roots.clear();
            }
        } else if (!item.id) {
            for (const auto &child : item.children)
                self(self, *child);
        }
    };
    const auto stage = [&](Serial id, const Element *declaration, usize position, bool recycle, const SubcomposeSlot *trace_slot = nullptr) -> ComposeResult<empty> {
        if (next->insert(id, usize(position)).is_some())
            return Err(ComposeError(ComposeStage::Key));
        Rc<ComposeInstance> old;
        if (committed)
            if (auto previous = (*committed)->get(id))
                old = instance.children[**previous].clone();
        if (!declaration && !old)
            return Err(ComposeError(ComposeStage::Key));
        const auto &child = declaration ? *declaration : old->element;
        if (recycle && declaration && old && compatible(element_data(child), element_data(old->element)))
            for (const auto &previous : old->children)
                recycle_parked(recycle_parked, *previous);
        return stage_child(draft, child, rstd::move(old), position, force || recycle, !seeds, environment, saved, descendants, overlays, trace_slot);
    };
    if (declarations) {
        for (usize i {}; i < count; ++i) {
            const auto &slot = (*declarations)[i];
            if (slot.declaration && SubcomposeSlots::identity(*slot.declaration) != Some(Serial(slot.id)))
                return Err(ComposeError(ComposeStage::Key));
#if LITO_FEAT_COMPOSE_STATISTICS
            const auto before = draft.children.len();
#endif
            auto staged = stage(slot.id, slot.declaration ? &*slot.declaration : nullptr, i, slot.recycle, tracing() && slot.origin != LazySlotOrigin::None ? &slot : nullptr);
            if (staged.is_err())
                return staged;
#if LITO_FEAT_COMPOSE_STATISTICS
            if (request && statistics_ && !instance.layout_subcompose_environment)
                if (auto *row = statistics_.get()->window(element_data(instance.element).source, request->cause)) {
                    if (draft.children.len() != before)
                        ++row->reconciled;
                    else
                        ++row->skipped;
                }
#endif
        }
    } else {
        for (usize i {}; i < count; ++i) {
            const auto id = SubcomposeSlots::identity(instance.children[i]->element);
            if (!id)
                return Err(ComposeError(ComposeStage::Key));
            auto staged = stage(*id, nullptr, i, false);
            if (staged.is_err())
                return staged;
        }
    }
    for (const auto &child : instance.children) {
        const auto id = SubcomposeSlots::identity(child->element);
        if (!committed || !id || !next->contains_key(*id))
            retire(child.clone());
    }
    draft.subcompose_index = Some(rstd::move(next));
    return Ok(empty {});
}

void ComposeBuild::trace_lazy_slot(const SubcomposeSlot &slot, const ComposeDraft &parent, const ElementData &child,
                                   const ComposeInstance *old, const CompositionEnvironment &environment,
                                   bool reconciled, bool shared) {
    if (trace_.lazy_slots.len() >= lazy_trace_capacity_) {
        if (trace_.lazy_slots_omitted != ~Serial {})
            ++trace_.lazy_slots_omitted;
        return;
    }
    LazySlotTraceEntry entry { .list = child.source, .origin = slot.origin, .reconciled = reconciled };
    if (reconciled && slot.origin == LazySlotOrigin::Unchanged) {
        if (!old) {
            entry.cause = LazySlotCause::MissingInstance;
        } else if (!shared) {
            entry.cause = slot.replacement != LazySlotCause::None ? slot.replacement : LazySlotCause::NewDeclaration;
            entry.trigger = element_data(parent.element).source;
        } else if (parent.promoted) {
            entry.cause = LazySlotCause::ParentPromoted;
            entry.trigger = element_data(parent.element).source;
        } else {
            // Report the first invalidated descendant on the indexed route.
            for (auto current = old; current;) {
                entry.trigger = element_data(current->element).source;
                if (slots->stamp(current->anchor)) {
                    entry.cause = LazySlotCause::ScopeInvalidated;
                    if (current->scope)
                        entry.reason = invalidation_reason(*current->scope);
                    break;
                }
                auto route = routes_.get(current->anchor);
                if (!route)
                    break;
                if ((*route)->subcomposition) {
                    entry.cause = LazySlotCause::NestedRequest;
                    break;
                }
                auto &children = (*route)->children;
                if (children.is_empty() || children[usize()] >= current->children.len())
                    break;
                current = current->children[children[usize()]].get();
            }
            if (entry.cause == LazySlotCause::None) {
                entry.cause = environment.changed(old->inherited_reads.as_slice()) ? LazySlotCause::LocalsChanged
                                                                                   : LazySlotCause::Unknown;
                entry.trigger = element_data(old->element).source;
            }
        }
    }
    trace_.lazy_slots.push(rstd::move(entry));
}

static auto same_item(const ElementData &a, const ElementData &b) -> bool {
    return a.item.get() == b.item.get() || (a.item && b.item && a.item->parent == b.item->parent && a.item->data == b.item->data);
}

auto ComposeBuild::stage_child(ComposeDraft &draft, const Element &declaration, Rc<ComposeInstance> old, usize position,
                               bool force, bool subcomposed, const CompositionEnvironment &environment,
                               SavedScopeCursor saved, Vec<ComposeRoot> &descendants, Vec<ComposeRoot> &overlays,
                               const SubcomposeSlot *trace_slot)
    -> ComposeResult<empty> {
    const auto &child = element_data(declaration);
    // A detached child did not inherit the enclosing saveable cursor.
    if (!old && !speculative && !saved.item && child.sibling_key() && draft.instance->detached_children)
        for (const auto &candidate : (*draft.instance->detached_children)->slots)
            if (same_identity(child, element_data(candidate->element)) && compatible(child, element_data(candidate->element))) {
                old = candidate.clone();
                break;
            }
    const bool shared = old && &child == &element_data(old->element);
    const bool retained = shared && child.reuse_when_shared && !draft.promoted && !old->detached && !saved.item &&
                          !saved.read_only && !old->saveable_read_only;
    const bool edge_changed = item_scope_.changed || (old && !same_item(child, element_data(old->element)));
    const bool child_force = edge_changed || (subcomposed ? !shared || draft.promoted
                                                          : (force && !retained) || (old && old->subcompose_index && !shared));
    if (old && !child_force && (shared || (child.precompose == element_data(old->element).precompose && child.retain_native == element_data(old->element).retain_native && child.premeasure == element_data(old->element).premeasure && compatible(child, element_data(old->element)))) &&
        !needs_visit(*old, environment)) {
        auto claimed = claim_reused(old);
        if (claimed.is_err())
            return claimed;
        ++skipped_groups;
        if (child.evaluation != evaluation)
            trace_retained(*old, RecomposeActivity::Skipped);
        committed_roots(*old, descendants);
        committed_overlays(*old, overlays);
        if (trace_slot)
            trace_lazy_slot(*trace_slot, draft, child, old.get(), environment, false, shared);
        draft.committed_children.push(rstd::move(old));
        return Ok(empty {});
    }
    const SavedPathFrame child_path { saved.path, &child, position };
    if (saved.item)
        saved.path = &child_path;
    if (trace_slot)
        trace_lazy_slot(*trace_slot, draft, child, old.get(), environment, true, shared);
    auto built = reconcile(declaration, rstd::move(old), child_force, environment, saved);
    if (built.is_err()) {
        auto error = built.unwrap_err();
        if (!error.source.line())
            error.source = child.source;
        auto label = sibling_label(child, position);
        error.path = rstd::format("{}/{}", label.as_str(), error.path.as_str());
        return Err(rstd::move(error));
    }
    auto child_plan = built.unwrap();
    child_plan.get()->position = position;
    append_roots(*child_plan, descendants);
    append_overlays(*child_plan, overlays);
    draft.committed_children.push(child_plan->instance.clone());
    draft.children.push(rstd::move(child_plan));
    return Ok(empty {});
}

auto ComposeBuild::route_children(ComposeDraft &draft, Vec<ComposeRoot> roots, Vec<ComposeRoot> overlays)
    -> ComposeResult<empty> {
    const auto &data = element_data(draft.element);
    if (data.item && data.kind != ElementKind::Native && data.kind != ElementKind::Custom &&
        (roots.len() != usize(1) || data.overlay == OverlayRole::Portal)) {
        auto error = ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue));
        error.operation = String::make("layout item requires exactly one direct layout root"_str);
        error.source = data.source;
        return Err(rstd::move(error));
    }
    if (data.kind == ElementKind::Observer) {
        if (!roots.is_empty() || !overlays.is_empty() || draft.output)
            return Err(ComposeError(ComposeStage::Type));
        return Ok(empty {});
    }
    const auto hosts = [](OverlayRole role) {
        return role == OverlayRole::Host || role == OverlayRole::SingleChildHost;
    };
    const bool host = hosts(data.overlay);
    const bool native = data.kind == ElementKind::Native || data.kind == ElementKind::Custom;
    if (data.overlay == OverlayRole::SingleChildHost && roots.len() != usize(1))
        return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
    if (data.overlay == OverlayRole::Portal) {
        for (auto root : overlays)
            roots.push(rstd::move(root));
        draft.overlays = rstd::move(roots);
    } else if (host) {
        for (auto root : overlays)
            roots.push(rstd::move(root));
    } else
        draft.overlays = rstd::move(overlays);
    draft.overlays_unchanged = false;
    if (native) {
        Vec<ComposeRoot> before;
        for (const auto &child : draft.instance->children)
            committed_roots(*child, before);
        if (hosts(element_data(draft.instance->element).overlay))
            for (const auto &child : draft.instance->children)
                committed_overlays(*child, before);
        const bool owns_children = draft.sparse ? draft.instance->owns_children : draft.owns_children;
        if (!owns_children && !same_roots(before, roots)) {
            if (draft.node.is_none())
                draft.node = Some(edit.existing(*draft.instance->id));
            children(*draft.node, roots);
        }
        if (!draft.sparse)
            draft.roots.push({ draft.node, draft.instance->id });
    } else {
        if (data.overlay != OverlayRole::Portal)
            draft.roots = rstd::move(roots);
        draft.roots_unchanged = false;
    }
    return Ok(empty {});
}

void ComposeBuild::stage_modifier_retirement(const AttachedBehaviorSlot &slot, UiId target) {
    if (slot.input || slot.input_group) {
        auto role = slot.role;
        behaviors.push(Box<rstd::dyn<rstd::FnMut<Result<empty, InputError>(
                           EventRouter &,
                           EventRouter::BehaviorEdit &,
                           const UiDocument::PreparedEdit &)>>>::
                           make([target, role](EventRouter &input, EventRouter::BehaviorEdit &edit, const UiDocument::PreparedEdit &) {
                               return input.retire_behavior(edit, target, role, true);
                           }));
    }
    for (const auto &delegate : slot.delegates)
        stage_modifier_retirement(*delegate, target);
}

auto ComposeBuild::reconcile_modifiers(ComposeDraft &draft, const Vec<Rc<AttachedBehaviorSlot>> &previous_chain,
                                       slice<BehaviorDeclaration> declarations, Vec<NodeStateKey> &input_order,
                                       Option<usize> owner) -> ComposeResult<empty> {
    auto matches = detail::match_modifier_chain(previous_chain, declarations);
    for (usize i {}; i < declarations.len(); ++i) {
        if (draft.attached.len() >= usize(65536))
            return Err(ComposeError(ComposeStage::Limit));
        const auto &declaration = declarations[i];
        Rc<AttachedBehaviorSlot> slot;
        if (auto previous = matches.previous(i))
            slot = previous_chain[*previous].clone();
        const auto *kind = owner ? "delegate" : "modifier";
        auto at_modifier = [kind, i](ComposeError error) {
            if (error.path.is_empty())
                error.path = rstd::format("{}[{}]", kind, i);
            return Err(rstd::move(error));
        };
        ModifierDelegates delegates;
        {
            auto reading = acquire_read();
            if (reading.is_err())
                return at_modifier(ComposeError(ComposeStage::Prepare, Some(reading.unwrap_err())));
            auto guard = reading.unwrap();
            if (!slot) {
                auto made = declaration.element->create();
                if (made.is_err())
                    return at_modifier(made.unwrap_err());
                slot = make_composition_rc<AttachedBehaviorSlot>(declaration.element->type(), made.unwrap());
            }
            if (owner && slot->node->layout())
                return at_modifier(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
            auto valid = declaration.element->validate(*slot.get()->node.get());
            if (valid.is_err())
                return at_modifier(valid.unwrap_err());
            auto populated = declaration.element->delegates(*slot.get()->node.get(), delegates);
            if (populated.is_err())
                return at_modifier(populated.unwrap_err());
        }
        if (!speculative && slot->node->input()) {
            input_order.push(NodeStateKey(slot->role));
            if (!slot->input || !slot->input->alive()) {
                if (draft.node.is_none())
                    draft.node = Some(edit.existing(*draft.instance->id));
                behaviors.push(
                    Box<rstd::dyn<rstd::FnMut<Result<empty, InputError>(EventRouter &, EventRouter::BehaviorEdit &, const UiDocument::PreparedEdit &)>>>::
                        make([slot = slot.clone(), node = *draft.node, delegated = owner.is_some()](EventRouter &input, EventRouter::BehaviorEdit &edit, const UiDocument::PreparedEdit &document) mutable {
                            auto binding = slot.get()->node.get()->prepare_input(input, edit, document, node, slot->role, delegated);
                            if (binding.is_err())
                                return Result<empty, InputError>(Err(binding.unwrap_err()));
                            slot.get()->input = Some(binding.unwrap());
                            return Result<empty, InputError>(Ok(empty {}));
                        }));
            }
        }
        const auto index = draft.attached.len();
        draft.attached.push({ slot.clone(), declaration.element.clone(), owner });
        if (!delegates.declarations_.is_empty() || !slot->delegates.is_empty()) {
            auto reconciled = reconcile_modifiers(draft, slot->delegates, delegates.declarations_.as_slice(), input_order, Some(usize(index)));
            if (reconciled.is_err()) {
                auto error = reconciled.unwrap_err();
                error.path = rstd::format("{}[{}]/{}", kind, i, error.path.as_str());
                return Err(rstd::move(error));
            }
        }
    }
    usize next {};
    for (usize i {}; i < previous_chain.len(); ++i) {
        auto retained = matches.previous(next);
        while (!retained && next < declarations.len())
            retained = matches.previous(++next);
        if (retained && *retained == i) {
            ++next;
            continue;
        }
        const auto &previous = previous_chain[i];
        retired_behaviors.push(previous.clone());
        if (!speculative && draft.instance->id)
            stage_modifier_retirement(*previous, *draft.instance->id);
    }
    return Ok(empty {});
}

auto ComposeBuild::evaluate_call(ComposeDraft &draft, bool &force, const CompositionEnvironment &environment,
                                 SavedScopeCursor saved, Vec<Element> &children) -> ComposeResult<empty> {
    const auto &data = element_data(draft.element);
    auto refresh_modifiers = force;
    auto scope = draft.instance->scope ? draft.instance->scope.clone() : make_composition_rc<ScopeState>();
    const bool conditional = scope->dirty && !draft.fresh && !draft.promoted && !data.precompose && !speculative &&
                             scope->can_validate();
    const bool locals_changed = (!scope->dirty || conditional) && environment.changed(scope->local_reads.as_slice());
    const bool needs_refresh = locals_changed || (scope->dirty && !conditional);
    const auto activation = !data.precompose && !speculative && (draft.fresh || draft.promoted)
                                ? data.activation_reason
                                : RecomposeReason::None;
    bool parameters_changed {}, parameters_equal {};
    auto *evaluated = data.evaluation == evaluation ? &evaluated_calls[data.evaluated_call] : nullptr;
    if (evaluated) {
        if (evaluated->placed)
            return Err(ComposeError(ComposeStage::Key));
        evaluated->placed = true;
    }
    if (!evaluated && force && !draft.fresh &&
        (!needs_refresh || (data.precompose && element_data(draft.instance->element).precompose)) &&
        data.parameters) {
        const auto &previous_parameters = element_data(draft.instance->element).parameters;
        ++comparisons;
        if (previous_parameters && data.parameters->type() == previous_parameters->type() &&
            data.parameters->equal(*previous_parameters.get())) {
            force = false;
            parameters_equal = true;
        } else if (tracing() && previous_parameters)
            parameters_changed = data.parameters->comparable() && previous_parameters->comparable();
    }
    if (!evaluated && !force && conditional && !locals_changed) {
        auto reading = acquire_read();
        if (reading.is_err())
            return Err(ComposeError(ComposeStage::Evaluation, Some(reading.unwrap_err())));
        auto guard = reading.unwrap();
        if (validate_reads(*scope))
            draft.validated = scope->invalidation;
    }
    const bool scope_dirty = needs_refresh || (conditional && !draft.validated);
    auto evaluate = data.evaluation ? scope->restart.clone() : data.view.clone();
    const bool needs_evaluation = evaluate && (force || (scope_dirty && !data.precompose) || draft.fresh);
    if (evaluated) {
        draft.output = Some(Element(data.children[usize()]));
        if (evaluated->scope) {
            scope = (**evaluated->scope).scope.clone();
            evaluated->adopted = scope.get();
            draft.scope = Some(evaluated->scope.unwrap());
            evaluated->scope = None();
            force = true;
        } else {
            evaluated->adopted = evaluated->skipped.get();
            draft.validated = evaluated->validated;
            if (evaluated->skipped.get() == draft.instance->scope.get())
                force = false;
            else
                draft.transferred_scope = rstd::move(evaluated->skipped);
        }
    } else if (needs_evaluation && data.precompose && precompose_budget == usize()) {
        draft.precompose_failed = true;
    } else if (needs_evaluation) {
        if (data.precompose) {
            --precompose_budget;
            draft.precompose_reserved = true;
        }
        ++evaluations;
        draft.scope = Some(CompositionBox<ScopeDraft>::make_in(composition_allocator(), scope));
        (**draft.scope).precompose = data.precompose || speculative;
        CompositionContext context(*this, **draft.scope, data.source, environment, saved);
        const auto trace_len = trace_.entries.len();
        const auto trace_omitted = trace_.omitted;
        auto evaluated = [&]() -> ComposeResult<Option<Element>> {
            compiler::Activation active_context(context);
            auto read = acquire_read();
            if (read.is_err())
                return Err(ComposeError(ComposeStage::Evaluation, Some(read.unwrap_err())));
            auto guard = read.unwrap();
            if (tracing()
#if LITO_FEAT_COMPOSE_STATISTICS
                || statistics_
#endif
            ) {
                auto reason = invalidation_reason(*scope) | activation;
                if (!draft.instance->scope)
                    reason = reason | RecomposeReason::NewScope;
                if (locals_changed)
                    reason = reason | RecomposeReason::LocalsChanged;
                if (parameters_changed)
                    reason = reason | RecomposeReason::ParametersChanged;
                trace_scope(*scope.get(), data.source, RecomposeActivity::Evaluated, reason, data.precompose, &data);
            }
            try {
                return Ok(evaluate.get()->invoke->operator()(context));
            } catch (ComposeError &error) {
                if (!error.source.line())
                    error.source = data.source;
                return Err(rstd::move(error));
            }
        }();
        if (evaluated.is_err()) {
            if (!data.precompose)
                return Err(evaluated.unwrap_err());
            trace_.entries.truncate(trace_len);
            trace_.omitted = trace_omitted;
            draft.precompose_failed = true;
            draft.scope = None();
        } else {
            draft.output = evaluated.unwrap();
            if (data.evaluation && (!(**draft.scope).reads.is_empty() || !(**draft.scope).local_reads.is_empty()))
                (**draft.scope).restart = rstd::move(evaluate);
            force = true;
        }
    } else if (draft.instance->output.is_some())
        draft.output = Some(Element(*draft.instance->output));
    else if (data.evaluation && !data.children.is_empty())
        draft.output = Some(Element(data.children[usize()]));
    else if (!data.precompose && !(evaluate && evaluate->observer))
        return Err(ComposeError(ComposeStage::Type));
    if (!evaluated && !needs_evaluation) {
        const bool skip = parameters_equal || draft.validated;
        if (skip)
            ++skipped;
        const auto reason = draft.validated ? RecomposeReason::ObservedState : activation;
        trace_scope(*scope.get(), data.source, skip ? RecomposeActivity::Skipped : RecomposeActivity::Visited, reason, data.precompose, &data);
    }
    if (draft.scope)
        for (auto &action : (**draft.scope).actions)
            actions.push(rstd::move(action));
    if (data.precompose) {
        for (const auto &child : draft.instance->children) {
            if (draft.scope.is_none() && !draft.precompose_failed) {
                draft.committed_children.push(child.clone());
            } else {
                retire(child.clone());
            }
        }
        return Ok(empty {});
    } else {
        if (draft.promoted && draft.scope.is_none())
            for (const auto &action : scope->deferred_actions)
                actions.push(CommitAction::make([action = action.clone()](CommittedContext &context) mutable {
                    return (*action.get())->operator()(context);
                }));
        if (draft.output) {
            auto modified = apply_modifiers(Element(*draft.output), data.modifiers.as_slice());
            if (modified.is_err())
                return Err(modified.unwrap_err());
            children.push(modified.unwrap());
        }
        const auto &retained = draft.transferred_scope ? draft.transferred_scope : scope;
        const auto &observers = draft.scope ? (**draft.scope).observers : retained->observers;
        for (const auto &observer : observers)
            children.push(ElementAccess::make(observer.record_.clone()));
    }
    if (refresh_modifiers && (!data.modifiers.is_empty() || !element_data(draft.instance->element).modifiers.is_empty()))
        force = true;
    return Ok(empty {});
}

auto ComposeBuild::prepare_output(ComposeDraft &draft, bool force, Vec<Element> &children,
                                  const CompositionEnvironment &environment) -> ComposeResult<empty> {
    const auto &data = element_data(draft.element);
    if (data.kind != ElementKind::Custom)
        for (const auto &child : data.children)
            children.push(Element(child));
    if ((data.kind == ElementKind::Fragment || data.kind == ElementKind::Provider) && !data.modifiers.is_empty()) {
        auto error = ComposeError(ComposeStage::Type);
        error.operation = String::make("apply modifiers to a concrete root inside Fragment or Provider"_str);
        error.source = data.source;
        return Err(rstd::move(error));
    }
    if (data.kind == ElementKind::Native) {
        const bool container = data.layout == LayoutKind::Row || data.layout == LayoutKind::Column || data.layout == LayoutKind::Stack;
        if (container)
            draft.rtl = layout_direction_rtl(environment, draft.layout_locale);
        if (force || draft.fresh || draft.rtl != draft.instance->rtl) {
            auto style = data.style;
            if (container)
                style.container.rtl = draft.rtl;
            auto node = draft.fresh ? edit.create(data.layout, style) : edit.existing(*draft.instance->id);
            draft.node = Some(node);
            if (draft.fresh) {
                edit.style(node, style);
            } else {
                auto previous = element_data(draft.instance->element).style;
                if (container)
                    previous.container.rtl = draft.instance->rtl;
                edit.style(node, NodeStylePatch::difference(previous, style));
            }
            if (data.text.is_some()) {
                if (draft.fresh)
                    edit.text(node, UiTextValue(*data.text));
                else
                    edit.text(node, UiTextValue(*data.text), *element_data(draft.instance->element).text);
            }
            if (data.image.is_some()) {
                auto &source = *data.image;
                UiImageValue value { source.data.is_some() ? Some(ImageData(*source.data)) : None<ImageData>(),
                                     source.fit,
                                     source.sampling,
                                     source.tint,
                                     source.radial,
                                     source.resident };
                if (draft.fresh)
                    edit.image(node, rstd::move(value));
                else
                    edit.image(node, rstd::move(value), *element_data(draft.instance->element).image);
            }
        }
    } else if (data.kind == ElementKind::Custom) {
        if (force || draft.fresh) {
            draft.subcompose_slots = false;
            PrepareContext context(*this, draft);
            auto adapter = data.adapter.clone();
            auto prepared = [&]() -> ComposeResult<UiNodeRef> {
                auto read = acquire_read();
                if (read.is_err())
                    return Err(ComposeError(ComposeStage::Prepare, Some(read.unwrap_err())));
                auto guard = read.unwrap();
                return adapter.get()->value->prepare(context, draft.instance->id, data.style);
            }();
            if (prepared.is_err())
                return Err(prepared.unwrap_err());
            draft.node = Some(prepared.unwrap());
        }
    }
    return Ok(empty {});
}

auto ComposeBuild::prepare_bindings(ComposeDraft &draft, const CompositionEnvironment &environment,
                                    const ItemScope &scope) -> ComposeResult<empty> {
    const auto &data = element_data(draft.element);
    if (!data.behaviors.is_empty() || !draft.instance->attached.is_empty())
        draft.modifier_environment = environment;
    Vec<NodeStateKey> input_order;
    auto reconciled = reconcile_modifiers(draft, draft.instance->attached, data.behaviors.as_slice(), input_order);
    if (reconciled.is_err())
        return Err(reconciled.unwrap_err());
    if (scope.item || scope.changed || !draft.attached.is_empty() || !draft.instance->attached.is_empty()) {
        auto reading = acquire_read();
        if (reading.is_err())
            return Err(ComposeError(ComposeStage::Prepare, Some(reading.unwrap_err())));
        auto guard = reading.unwrap();
        ParentData parent_data;
        for (auto i = draft.attached.len(); i > usize(); --i)
            draft.attached[i - usize(1)].element->modify_parent_data(parent_data);
        if (parent_data.has_container_options()) {
            auto error = ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue));
            error.operation = String::make("built-in child options require a layout item"_str);
            error.source = data.source;
            return Err(rstd::move(error));
        }
        if (!draft.node)
            draft.node = Some(edit.existing(*draft.instance->id));
        if (scope.item)
            parent_data.merge(scope.item->data);
        edit.parent_data(*draft.node, rstd::move(parent_data));
        if (layout_drafting) {
            Vec<UiLayoutModifier> modifiers;
            for (const auto &attached : draft.attached) {
                if (!attached.slot->node->layout())
                    continue;
                auto receiver = attached.slot->node.clone();
                const auto &applied = attached.slot->applied;
                if (applied && applied.get() != attached.element.get() && !applied->equivalent(*attached.element)) {
                    auto updated = attached.element->create();
                    if (updated.is_err())
                        return Err(updated.unwrap_err());
                    receiver = updated.unwrap();
                }
                modifiers.push(UiLayoutModifier {
                    attached.slot->role,
                    decltype(UiLayoutModifier::measure)::make(
                        [receiver = rstd::move(receiver)](ModifierMeasureContext &context, LayoutConstraints limits) mutable {
                            return receiver.get()->measure(context, limits);
                        }) });
            }
            edit.layout_modifiers(*draft.node, rstd::move(modifiers));
        }
    }
    if (!input_order.is_empty()) {
        if (draft.node.is_none())
            draft.node = Some(edit.existing(*draft.instance->id));
        behaviors.push(Box<rstd::dyn<rstd::FnMut<Result<empty, InputError>(
                           EventRouter &,
                           EventRouter::BehaviorEdit &,
                           const UiDocument::PreparedEdit &)>>>::
                           make([node = *draft.node, order = rstd::move(input_order)](
                                    EventRouter &input,
                                    EventRouter::BehaviorEdit &edit,
                                    const UiDocument::PreparedEdit &document) mutable {
                               return input.prepare_behavior_order(edit, document.id(node), rstd::move(order));
                           }));
    }
    if (!draft.owns_children) {
        if (draft.node.is_none())
            draft.node = Some(edit.existing(*draft.instance->id));
        auto kind = session.document().node_kind(edit, *draft.node);
        if (kind.is_err())
            return Err(ComposeError(ComposeStage::Prepare, Some(kind.unwrap_err())));
        if (accepts_children(kind.unwrap()))
            edit.claim_children(*draft.node, tree_owner);
    }
    return Ok(empty {});
}

auto ComposeBuild::begin_reconcile(const Element &value, Rc<ComposeInstance> previous, bool force,
                                   const CompositionEnvironment &environment, SavedScopeCursor saved)
    -> ComposeResult<ReconcileStart> {
    if (++nodes > usize(65536))
        return Err(ComposeError(ComposeStage::Limit));
    const auto &data = element_data(value);
    if (previous && !layout_drafts_.is_empty())
        if (auto staged = layout_drafts_.remove(previous->anchor)) {
            auto draft = rstd::move(staged->tree);
            if (&data != &element_data(previous->element) || force || slots->stamp(previous->anchor) != draft->invalidation ||
                environment.changed(previous->inherited_reads.as_slice()))
                return Err(ComposeError(ComposeStage::Prepare, Some(UiError::StaleBase)));
            return Ok(ReconcileStart { rstd::move(draft), saved, {}, force, true });
        }
    if (data.error != ElementError::None) {
        auto error = ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue));
        error.operation = String::make(data.error == ElementError::ContainerStyle
                                           ? "Element::style cannot set container options, configure the container when creating it"_str
                                           : "text modifier requires a text root"_str);
        error.source = data.source;
        return Err(rstd::move(error));
    }
    if (data.kind == ElementKind::Movable && !data.movable)
        return Err(ComposeError(ComposeStage::Type));
    if (previous && previous->id.is_some() && !session.document().valid(*previous->id))
        return Err(ComposeError(ComposeStage::External, Some(UiError::InvalidId)));
    if (previous && !compatible(data, element_data(previous->element))) {
        retire(previous);
        previous = {};
    }
    const bool read_only = saved.read_only || (data.saved_item && data.saved_item->access == SaveableAccess::ReadOnly);
    Rc<SavedItemValues> saved_preview;
    if (data.saved_item) {
        if (read_only && previous && !previous->detached && !element_data(previous->element).precompose) {
            saved_preview = previous->saved_preview.clone();
        } else if (!previous || previous->detached || element_data(previous->element).precompose || !previous->saved_activation) {
            saved_preview = data.saved_item->holder->peek(data.saved_item->key);
            if (previous && element_data(previous->element).precompose && element_data(previous->element).saved_item &&
                previous->saved_preview.get() != saved_preview.get()) {
                retire(previous);
                previous = {};
            }
        }
    }
    bool relocating_movable {};
    if (data.kind == ElementKind::Movable) {
        if (speculative)
            return Err(ComposeError(ComposeStage::Prepare, Some(UiError::Cancelled)));
        auto indexed = slots->movable(data.movable->identity);
        if (indexed && indexed->saveable_read_only != read_only)
            return Err(ComposeError(ComposeStage::Key));
        relocating_movable = indexed && indexed.get() != previous.get();
        if (previous && previous.get() != indexed.get())
            retire(previous);
        previous = rstd::move(indexed);
    }
    auto plan = make_composition_rc<ComposeDraft>();
    auto &draft = *plan.get();
    draft.element = value;
    draft.saveable_read_only = read_only;
    draft.fresh = !previous;
    draft.instance = previous ? previous.clone() : make_composition_rc<ComposeInstance>();
    draft.invalidation = slots->stamp(draft.instance->anchor);
    if (data.saved_item) {
        draft.saved_preview = rstd::move(saved_preview);
        saved = { &data, draft.saved_preview.get(), nullptr, read_only };
    }
    Option<usize> movable_claim;
    if (data.kind == ElementKind::Movable) {
        auto claimed = claim_movable(data.movable.clone(), draft.instance.clone(), relocating_movable);
        if (claimed.is_err())
            return Err(claimed.unwrap_err());
        movable_claim = Some(claimed.unwrap());
    }
    draft.promoted =
        previous && (element_data(previous->element).precompose || previous->detached) && !data.precompose && !speculative;
    const bool same_declaration = previous && &data == &element_data(previous->element);
    if (data.precompose)
        draft.precompose_environment = environment;
    if (draft.promoted && (data.kind == ElementKind::Custom || previous->detached_parent))
        force = true;
    if (previous)
        force |= relocating_movable || item_scope_.changed || !same_item(data, element_data(previous->element)) ||
                 data.retain_native != element_data(previous->element).retain_native ||
                 data.premeasure != element_data(previous->element).premeasure ||
                 (previous->subcompose_index && !same_declaration);
    if (previous && !force && !draft.promoted && !needs_visit(*previous, environment)) {
        auto claimed = claim_reused(previous, data.kind == ElementKind::Movable);
        if (claimed.is_err())
            return Err(claimed.unwrap_err());
        draft.reused = true;
        draft.roots_unchanged = true;
        draft.overlays_unchanged = true;
        if (data.evaluation != evaluation)
            trace_retained(*previous, RecomposeActivity::Skipped);
        if (movable_claim.is_some()) {
            committed_roots(*previous, claims[*movable_claim].after);
            committed_overlays(*previous, claims[*movable_claim].after);
        }
    }
    const auto complete = draft.reused;
    return Ok(ReconcileStart { rstd::move(plan), saved, movable_claim, force, complete });
}

auto ComposeBuild::reconcile(Element value, Rc<ComposeInstance> prior, bool forced,
                             CompositionEnvironment environment, SavedScopeCursor cursor)
    -> ComposeResult<Rc<ComposeDraft>> {
    const auto &declaration = element_data(value);
    if (item_scope_.grid && declaration.item && declaration.item->data.get(row_child_weight)) {
        auto error = ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue));
        error.operation = String::make("Grid does not support RowItem weight"_str);
        error.source = declaration.source;
        return Err(rstd::move(error));
    }
    if (declaration.item && (item_scope_.item || item_scope_.parent != declaration.item->parent ||
                             declaration.overlay == OverlayRole::Portal || declaration.error == ElementError::LayoutItem)) {
        auto error = ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue));
        const auto role = declaration.item->parent == LayoutKind::Row ? "RowItem"_str : declaration.item->parent == LayoutKind::Column ? "ColumnItem"_str
                                                                                                                                       : "StackItem"_str;
        const auto parent = item_scope_.parent == LayoutKind::Row ? "Row"_str : item_scope_.parent == LayoutKind::Column ? "Column"_str
                                                                            : item_scope_.parent == LayoutKind::Stack    ? "Stack"_str
                                                                                                                         : "non-container"_str;
        error.operation = rstd::format("invalid or nested {} under {}", role, parent);
        error.source = declaration.source;
        return Err(rstd::move(error));
    }
    const auto *previous_parent = prior.get();
    auto started = begin_reconcile(value, rstd::move(prior), forced, environment, cursor);
    if (started.is_err())
        return Err(started.unwrap_err());
    auto [plan, saved, movable_claim, force, complete] = started.unwrap();
    if (complete)
        return Ok(rstd::move(plan));
    auto &draft = *plan.get();
    const auto *previous = draft.fresh ? nullptr : draft.instance.get();
    const auto &data = element_data(draft.element);
    struct RestoreScope {
        ItemScope &target;
        ItemScope saved;
        ~RestoreScope() { target = saved; }
    } restore { item_scope_, item_scope_ };
    auto scope = item_scope_;
    if (data.item)
        scope.item = data.item.get();
    if (previous && (previous_parent != previous || !same_item(data, element_data(previous->element))))
        scope.changed = true;
    const bool native = data.kind == ElementKind::Native || data.kind == ElementKind::Custom;
    const auto &flow = data.style.container.linear.flow;
    item_scope_ = native ? ItemScope { .parent = data.layout, .grid = flow && flow->min_column_width > 0 } : scope;
    const bool same_declaration = previous && &data == &element_data(previous->element);
    const InvalidationRoute *route = nullptr;
    if (same_declaration)
        if (auto found = routes_.get(previous->anchor))
            route = &**found;
    if (same_declaration && !force && !draft.promoted && !previous->detached && !draft.invalidation && route &&
        (route->subcomposition || !route->children.is_empty()) &&
        !environment.changed(previous->inherited_reads.as_slice())) {
        auto provided = environment.extended(data.locals.as_slice());
        if (provided.is_err())
            return Err(provided.unwrap_err());
        draft.sparse = true;
        trace_retained(*previous, RecomposeActivity::Visited);
        if (route->subcomposition) {
            draft.replaces_children = true;
            draft.roots_unchanged = true;
            on_subcompose_commit(previous->anchor, route->subcomposition);
            Vec<ComposeRoot> descendants, overlays;
            auto replaced = replace_slots(draft, route->subcomposition.get(), false, provided.unwrap(), saved, descendants, overlays);
            if (replaced.is_err())
                return Err(replaced.unwrap_err());
            auto routed = route_children(draft, rstd::move(descendants), rstd::move(overlays));
            if (routed.is_err())
                return Err(routed.unwrap_err());
        } else {
            auto patched = reconcile_children(draft, route->children, provided.unwrap(), saved);
            if (patched.is_err())
                return Err(patched.unwrap_err());
        }
        if (movable_claim) {
            append_roots(draft, claims[*movable_claim].after);
            append_overlays(draft, claims[*movable_claim].after);
        }
        return Ok(rstd::move(plan));
    }
    if (data.retain_native) {
        auto scope = draft.instance->scope ? draft.instance->scope.clone() : make_composition_rc<ScopeState>();
        draft.scope = Some(CompositionBox<ScopeDraft>::make_in(composition_allocator(), rstd::move(scope)));
        (**draft.scope).precompose = true;
        draft.output = Some(Element {});
        for (const auto &child : draft.instance->children) {
            parked.push(child.clone());
            draft.committed_children.push(child.clone());
        }
        return Ok(rstd::move(plan));
    }
    for (const auto &payload : draft.instance->native)
        draft.native.push(payload.clone());
    draft.owns_children = draft.instance->owns_children;
    draft.subcompose_slots = draft.instance->subcompose_index.is_some();
    Vec<Element> children;
    if (data.kind == ElementKind::Component || data.kind == ElementKind::Observer || data.kind == ElementKind::Movable) {
        auto evaluated = evaluate_call(draft, force, environment, saved, children);
        if (evaluated.is_err())
            return Err(evaluated.unwrap_err());
        if (data.precompose)
            return Ok(rstd::move(plan));
    } else {
        auto prepared = prepare_output(draft, force, children, environment);
        if (prepared.is_err())
            return Err(prepared.unwrap_err());
    }
    if (!data.locals.is_empty()) {
        auto provided = environment.extended(data.locals.as_slice());
        if (provided.is_err())
            return Err(provided.unwrap_err());
        environment = provided.unwrap();
    }
    if (draft.detached_environment || draft.instance->detached_children)
        draft.detached_environment = Some(CompositionEnvironment(environment));
    if (draft.layout_subcompose_environment || draft.instance->layout_subcompose_environment)
        draft.layout_subcompose_environment = Some(CompositionEnvironment(environment));
    if (data.kind == ElementKind::Custom && !draft.subcompose_slots) {
        for (const auto &child : data.children)
            children.push(Element(child));
    }
    if (draft.owns_children && (draft.subcompose_slots || !children.is_empty()))
        return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
    Vec<ComposeRoot> descendants, overlays;
    const auto *request = draft.subcompose_slots && !draft.slot_seeds && same_declaration && route
                              ? route->subcomposition.get()
                              : nullptr;
    if (request)
        on_subcompose_commit(draft.instance->anchor, route->subcomposition);
    auto replaced = draft.subcompose_slots
                        ? replace_slots(draft, request, force, environment, saved, descendants, overlays)
                        : replace_children(draft, children, force, environment, saved, descendants, overlays);
    if (replaced.is_err())
        return Err(replaced.unwrap_err());
    if (data.kind == ElementKind::Native || data.kind == ElementKind::Custom) {
        auto bindings = prepare_bindings(draft, environment, scope);
        if (bindings.is_err())
            return Err(bindings.unwrap_err());
    }
    auto routed = route_children(draft, rstd::move(descendants), rstd::move(overlays));
    if (routed.is_err())
        return Err(routed.unwrap_err());
    if (movable_claim.is_some()) {
        for (auto root : draft.roots)
            claims[*movable_claim].after.push(ComposeRoot(root));
        append_overlays(draft, claims[*movable_claim].after);
    }
    return Ok(rstd::move(plan));
}

auto ScopeDraft::reuse_memory(MemoryKind kind, const Key &key, rstd::any::TypeId type, const EffectKeys &dependencies)
    -> ComposeResult<Option<Rc<MemorySlot>>> {
    if (memories.len() >= usize(4096))
        return Err(ComposeError(ComposeStage::Limit));
    for (const auto &slot : memories)
        if (slot->kind == kind && slot->key == key)
            return Err(ComposeError(ComposeStage::Key));
    for (auto &slot : scope.get()->memories)
        if (slot->kind == kind && slot->key == key) {
            if (slot->payload->type() != type)
                return Err(ComposeError(ComposeStage::Type));
            if (slot->dependencies == dependencies) {
                memories.push(slot.clone());
                return Ok(Some(slot.clone()));
            }
            break;
        }
    return Ok(None<Rc<MemorySlot>>());
}

auto ScopeDraft::add_memory(MemoryKind kind, Key key, Rc<MemoryPayload> value, EffectKeys dependencies)
    -> Rc<MemorySlot> {
    auto slot = make_composition_rc<MemorySlot>(rstd::move(key), kind, rstd::move(value), rstd::move(dependencies));
    memories.push(slot.clone());
    return slot;
}

void CompositionRuntime::invalidate(ScopeInvalidation cause) {
    if (slots_->root && slots_->root->scope)
        slots_.get()->invalidate(*slots_.get()->root.get()->scope.get(), cause);
    signal.get()->invalidate();
}

auto CompositionRuntime::take_diagnostics() -> ComposeDiagnostics {
    return rstd::exchange(signal.get()->diagnostics, ComposeDiagnostics {});
}

void CompositionRuntime::enable_recompose_trace(usize capacity) {
    trace_capacity_ = capacity;
    ++trace_generation_;
    trace_ = {};
}

void Composition::close() {
    if (runtime_)
        runtime_.get()->signal.get()->close();
    binding_.disconnect();
}

void Composition::invalidate() {
    if (runtime_)
        runtime_.get()->invalidate();
}

void Composition::retry_effects() {
    if (runtime_)
        runtime_.get()->retry_effects();
}

auto Composition::node_source(UiId node) const -> Option<NodeSource> {
    if (!runtime_ || runtime_->signal->closed || !node.valid() || node.session != runtime_->mount_.session)
        return None();
    return runtime_->slots_->node_source(node);
}

auto Composition::take_diagnostics() -> ComposeDiagnostics {
    return runtime_ ? runtime_.get()->take_diagnostics() : ComposeDiagnostics {};
}

void Composition::enable_recompose_trace(usize capacity) {
    if (runtime_)
        runtime_.get()->enable_recompose_trace(capacity);
}

auto Composition::drain_recompose_trace() -> RecomposeTrace {
    return runtime_ ? runtime_.get()->drain_recompose_trace() : RecomposeTrace {};
}
ScopeDraft::ScopeDraft(Rc<ScopeState> value) : scope(rstd::move(value)), invalidation(scope->invalidation) {}

ComposeBuild::ComposeBuild(UiSession &ui, vui::state::GraphView graph, Rc<ComposeSignal> source, const Rc<SlotTable> &table,
                           const UiTreeOwner &owner, usize &budget, const rstd::rc::Weak<CompositionRuntime> &composition)
    : session(ui), runtime(composition), tree_owner(owner), local(graph), signal(rstd::move(source)), slots(table.clone()),
      edit(owner.access()), precompose_budget(budget) {}

auto ComposeBuild::acquire_read() -> Result<UiDocument::ReadScope, UiError> {
    auto &document = session.document();
    return layout_drafting ? document.acquire_layout_read() : document.acquire_read();
}

void ComposeBuild::retire(Rc<ComposeInstance> instance) {
    retired_anchors_.insert(instance->anchor, empty {});
    retired.push(rstd::move(instance));
}

void ComposeBuild::committed_roots(const ComposeInstance &instance, Vec<ComposeRoot> &roots) {
    if (element_data(instance.element).precompose)
        return;
    if (instance.id.is_some())
        roots.push({ {}, instance.id });
    else
        for (auto id : instance.roots)
            roots.push({ {}, Some(id) });
}

CompositionContext::CompositionContext(ComposeBuild &build, ScopeDraft &draft, rstd::source_location source,
                                       CompositionEnvironment environment, SavedScopeCursor saved)
    : build_(build), draft_(draft), source_(source), environment_(rstd::move(environment)), saved_(saved) {}

auto PrepareContext::subcompose_slots() -> SubcomposeSlots {
    draft_.subcompose_slots = true;
    SubcomposeSlots slots;
    slots.runtime_ = build_.runtime;
    slots.parent_ = draft_.instance.downgrade();
    return slots;
}

auto PrepareContext::previous_style() const -> Option<NodeStyle> {
    return draft_.fresh ? None<NodeStyle>() : Some(NodeStyle(element_data(draft_.instance->element).style));
}

auto PrepareContext::detached_children() -> DetachedChildren {
    draft_.detached_environment = Some(CompositionEnvironment {});
    DetachedChildren children;
    children.runtime_ = build_.runtime;
    children.parent_ = draft_.instance.downgrade();
    return children;
}

auto PrepareContext::layout_subcompose_slots() -> SubcomposeSlots {
    draft_.layout_subcompose_environment = Some(CompositionEnvironment {});
    return subcompose_slots();
}

void PrepareContext::style(UiNodeRef id, NodeStyle value) {
    if (draft_.fresh)
        build_.edit.style(id, value);
    else
        build_.edit.style(id, NodeStylePatch::difference(element_data(draft_.instance->element).style, value));
}

CompositionRuntime::LayoutRound::LayoutRound(UiSession &session, CompositionRuntime &owner)
    : base(session.document().revision()), build(session, owner.graph_.view(), owner.signal, owner.slots_,
                                                 owner.children_claim_, precompose_budget, owner.weak_) {}

void CompositionRuntime::native_roots(const ComposeInstance &instance, Vec<UiId> &result, bool covered) {
    if (element_data(instance.element).precompose || element_data(instance.element).overlay == OverlayRole::Portal)
        covered = false;
    if (!covered && instance.id) {
        result.push(UiId(*instance.id));
        covered = true;
    }
    for (const auto &child : instance.children)
        native_roots(*child.get(), result, covered);
    if (instance.detached_children)
        for (const auto &child : (*instance.detached_children)->slots)
            native_roots(*child, result);
}

CompositionRuntime::CompositionRuntime(UiDocument &document, UiId mount, UiTreeOwner claim)
    : mount_(mount), children_claim_(rstd::move(claim)),
      slots_(make_composition_rc<SlotTable>()), signal(make_composition_rc<ComposeSignal>()) {
    signal.get()->document = &document;
    signal.get()->lifetime = document.lifetime();
}

auto CompositionRuntime::pending() const -> bool {
    return !signal->closed && (signal->pending || (signal->lifetime.alive() && !signal->document->valid(mount_)));
}

Composition::Composition(Rc<CompositionRuntime> runtime, Binding binding)
    : runtime_(rstd::move(runtime)), binding_(rstd::move(binding)) {}

Composition::~Composition() { close(); }

auto Composition::last_result() const -> Option<ComposeResult<CommitReport>> {
    return runtime_ ? runtime_->last_result() : None<ComposeResult<CommitReport>>();
}

void CompositionContext::add_commit_action(CommitAction action) {
    if (draft_.precompose)
        draft_.deferred_actions.push(make_composition_rc<CommitAction>(rstd::move(action)));
    else
        draft_.actions.push(rstd::move(action));
}

auto CompositionContext::read_local(LocalBinding fallback, rstd::any::TypeId type) -> ComposeResult<Rc<LocalValue>> {
    auto value = environment_.resolve(fallback);
    if (value.value_->type() != type)
        return Err(ComposeError(ComposeStage::Type));
    bool present {};
    for (const auto &entry : draft_.local_reads)
        present |= entry.fallback.identity() == fallback.identity();
    if (!present) {
        if (draft_.local_reads.len() >= usize(4096))
            return Err(ComposeError(ComposeStage::Limit));
        draft_.local_reads.push({ rstd::move(fallback), LocalBinding(value) });
    }
    return Ok(value.value_.clone());
}

SlotTable::SlotTable()
    : groups_(decltype(groups_)::make_in(composition_allocator())),
      invalidations_(decltype(invalidations_)::make_in(composition_allocator())),
      subcompositions_(decltype(subcompositions_)::make_in(composition_allocator())),
      movable_(decltype(movable_)::make_in(composition_allocator())),
      references_(decltype(references_)::make_in(composition_allocator())),
      detached_(decltype(detached_)::make_in(composition_allocator())) {}

} // namespace vui::compose

template auto vui::compose::CompositionContext::state<bool>(vui::compose::Key, bool)
    -> vui::compose::ComposeResult<vui::compose::State<bool>>;
template auto vui::compose::CompositionContext::read<bool>(vui::state::Value<bool>)
    -> vui::compose::ComposeResult<vui::state::ValueSnapshot<bool>>;
