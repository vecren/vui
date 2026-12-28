module vui.compose;
import :inputs;
import :controls;
import :focus;
import :lifecycle;
import :long_press;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

namespace vui::compose {
namespace {
struct EditMenuNode {
    TextFieldMenuAction requested;
    Option<PointerKey> held;
    auto attach(BehaviorContext &context, rstd::rc::Weak<EditMenuNode> receiver) -> ComposeResult<EffectLease> {
        return bind_touch_hold(context, [receiver](const LongPressEvent &event) {
            if (auto node = receiver.upgrade())
                node->get()->held = Some(PointerKey(event.pointer));
        });
    }
    void handle(EventContext &context, const RoutedEvent &event) {
        if (event.phase != RoutePhase::Target)
            return;
        const auto &input = event.input;
        auto request = context.context_menu_request();
        const bool hold = held == Some(PointerKey { input.device, input.pointer });
        if (hold && (input.type == EventType::PointerCancel || input.type == EventType::CaptureLost))
            held = None();
        if (hold && input.type == EventType::PointerUp) {
            held = None();
            request = Some(ContextMenuRequest { input.position, event.local });
        }
        if (!request)
            return;
        if (auto *field = context.document().state<TextFieldState>(event.current))
            if (auto menu = field->open_menu(context, *request, hold))
                requested(*menu);
    }
};
}
}

namespace rstd {
template <>
struct Impl<vui::Behavior, vui::compose::EditMenuNode> : ImplBase<vui::compose::EditMenuNode> {
    void handle(vui::EventContext &context, const vui::RoutedEvent &event) { self().handle(context, event); }
};
}

namespace vui::compose {
namespace {
struct EditMenuBehavior {
    using Node = EditMenuNode;
    TextFieldMenuAction requested;
    auto create() const -> ComposeResult<Node> { return Ok(Node { requested }); }
    auto update(Node &node, BehaviorContext &) const -> ComposeResult<empty> {
        node.requested = requested;
        return Ok(empty {});
    }
};

struct TextFieldActions {
    OptionalAction<TextFieldSubmitAction::Signature> submitted;
    OptionalAction<TextFieldEditedAction::Signature> edited;
    OptionalAction<TextFieldImageAction::Signature> image_pasted;
};

struct BasicTextFieldConfig {
    TextEdit model;
    BasicTextFieldOptions options;
    TextFormatValue format;

    BasicTextFieldConfig(const TextEdit &edit, BasicTextFieldOptions value)
        : model(edit.clone()), options(rstd::move(value)), format(options.appearance.format) {}

    auto appearance() const -> TextFieldStyle {
        auto value = options.appearance;
        value.format = format.view();
        return value;
    }
    auto behavior() const -> TextFieldOptions {
        return { .select_all_on_focus = options.select_all_on_focus,
                 .blur_on_submit = options.blur_on_submit,
                 .blur_on_cancel = options.blur_on_cancel,
                 .read_only = options.read_only,
                 .min_lines = options.min_lines,
                 .max_lines = options.max_lines,
                 .propagate_escape = options.propagate_escape,
                 .input_action = options.input_action,
                 .secure = options.secure,
                 .obfuscation = options.obfuscation,
                 .wheel_scroll = options.wheel_scroll,
                 .submit_on_enter = options.submit_on_enter,
                 .accept_images = bool(options.image_pasted) };
    }
};

struct BasicTextFieldElement {
    Rc<BasicTextFieldConfig> config;

    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        const auto appearance = config->appearance();
        const auto behavior = config->behavior();
        const auto edit_options = config->model.options();
        if (!appearance.valid() || !behavior.valid_for(edit_options) ||
            (edit_options.single_line && appearance.format.wrap != TextWrap::None))
            return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
        auto runtime = context.runtime<TextFieldActions>(
            []() -> ComposeResult<Rc<TextFieldActions>> {
                return Ok(rstd::rc::make_rc<TextFieldActions>());
            });
        if (runtime.is_err())
            return Err(runtime.unwrap_err());
        auto slot = runtime.unwrap();
        context.owns_children();
        style.focusable = true;
        style.hit_self = true;
        const auto node =
            previous ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Custom, style);
        if (auto before = context.previous_style()) {
            before->focusable = true;
            before->hit_self = true;
            context.edit().style(node, NodeStylePatch::difference(*before, style));
        }
        if (!previous) {
            NodeStyle child_style;
            child_style.hit_test_visible = false;
            const auto label = context.edit().create(LayoutKind::Text, child_style);
            const auto hint = context.edit().create(LayoutKind::Text, child_style);
            Vec<UiNodeRef> children;
            children.push(UiNodeRef(label));
            children.push(UiNodeRef(hint));
            context.edit().children(node, rstd::move(children));
            context.on_prepared(
                [node, label, hint, config = config.clone()](UiDocument::PreparedEdit &edit) -> ComposeResult<empty> {
                    auto state = edit.state(node, TextFieldState(config->model.clone(), config->appearance(), edit.id(label), edit.id(hint), config->behavior(), config->options.semantic_label.as_str()));
                    if (state.is_err())
                        return Err(ComposeError(ComposeStage::Prepare, Some(state.unwrap_err())));
                    return Ok(empty {});
                });
        }
        context.behavior<TextFieldState>(node);
        auto target = context.target();
        context.on_commit([target, first = context.first_activation(), slot, config = config.clone()](CommittedContext &committed) mutable -> ComposeResult<empty> {
            auto id = committed.resolve(target);
            if (id.is_err())
                return Err(id.unwrap_err());
            auto &ui = committed.session().document();
            auto *field = ui.state<TextFieldState>(*id);
            if (!field)
                return Err(ComposeError(ComposeStage::Effect, Some(UiError::InvalidId)));
            auto effect_error = [](TextFieldError failure) {
                ComposeError error(ComposeStage::Effect, failure.ui);
                error.input = failure.input;
                error.state = failure.state;
                return error;
            };
            if (first) {
                auto layout = ui.attach_layout<TextFieldState>(*id);
                if (layout.is_err())
                    return Err(ComposeError(ComposeStage::Effect, Some(layout.unwrap_err())));
                auto paint = ui.attach_paint<TextFieldState>(*id);
                if (paint.is_err())
                    return Err(ComposeError(ComposeStage::Effect, Some(paint.unwrap_err())));
                auto bound = field->bind(committed.session(), *id);
                if (bound.is_err())
                    return Err(effect_error(bound.unwrap_err()));
            }
            auto updated = field->configure(config->model, config->appearance(), config->options.placeholder.as_str(), config->behavior(), config->options.semantic_label.as_str());
            if (updated.is_err())
                return Err(effect_error(updated.unwrap_err()));
            slot.get()->submitted = config->options.submitted;
            slot.get()->edited = config->options.edited;
            slot.get()->image_pasted = config->options.image_pasted;
            return Ok(empty {});
        });
        context.on_mount([target, weak = slot.downgrade()](CommittedContext &committed) -> ComposeResult<EffectLease> {
            auto id = committed.resolve(target);
            if (id.is_err())
                return Err(id.unwrap_err());
            auto &document = committed.session().document();
            const auto invoke = [weak](auto member) {
                return [weak, member](EventContext &, const auto &value) {
                    if (auto slot = weak.upgrade())
                        if (auto action = slot->get()->*member)
                            (*action)(value);
                };
            };
            auto submitted = TextField::on_submitted(document, *id, invoke(&TextFieldActions::submitted));
            if (submitted.is_err())
                return Err(ComposeError(ComposeStage::Effect, submitted.unwrap_err().ui));
            auto edited = TextField::on_edited(document, *id, invoke(&TextFieldActions::edited));
            if (edited.is_err())
                return Err(ComposeError(ComposeStage::Effect, edited.unwrap_err().ui));
            auto pasted = TextField::on_image_pasted(document, *id, invoke(&TextFieldActions::image_pasted));
            if (pasted.is_err())
                return Err(ComposeError(ComposeStage::Effect, pasted.unwrap_err().ui));
            return Ok(EffectLease([submitted = submitted.unwrap(), edited = edited.unwrap(), pasted = pasted.unwrap()]() mutable {
                submitted.disconnect();
                edited.disconnect();
                pasted.disconnect();
            }));
        });
        return Ok(node);
    }
};
} // namespace

namespace detail {
auto focus_mode(ButtonOptions options) -> Focusability {
    return options.focus_on_press ? Focusability::Always : Focusability::SystemDefined;
}

auto configure_click_focus(BehaviorContext &context, ButtonOptions options) -> ComposeResult<empty> {
    auto result = context.session().input().set_modifier_focus_target(context.target(), context.role(), focus_mode(options));
    if (result.is_err()) {
        auto error = ComposeError(ComposeStage::Effect);
        error.input = Some(result.unwrap_err());
        return Err(rstd::move(error));
    }
    return Ok(empty {});
}

struct [[pmacro::derive("rstd::PartialEq")]] NativeButtonModifier {
    struct Node {
        static constexpr bool hit_test_at_modifier = true;
        ButtonOptions options;
        UiSession *session {};

        auto attach(BehaviorContext &context, rstd::rc::Weak<Node> receiver) -> ComposeResult<EffectLease> {
            auto result = configure_click_focus(context, options);
            if (result.is_err())
                return Err(result.unwrap_err());
            session = &context.session();
            return Ok(EffectLease([&input = context.session().input(), target = context.target(), role = context.role(), receiver] {
                input.clear_modifier_focus_target(target, role);
                if (auto node = receiver.upgrade())
                    node->get()->session = nullptr;
            }));
        }
        void handle(EventContext &context, const RoutedEvent &event) {
            if (auto *state = context.document().state<ButtonState>(event.current))
                state->handle(context, event);
        }
        auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
            if (session)
                if (auto *state = session->document().state<ButtonState>(context.paint().id()))
                    state->draw_background(context.paint(), session->input());
            return context.draw_content();
        }
    };
    ButtonStyle style;
    ButtonOptions options;

    auto create() const -> ComposeResult<Node> { return Ok(Node { options }); }
    auto update(Node &node, BehaviorContext &context) const -> ComposeResult<empty> {
        if (node.session && focus_mode(node.options) != focus_mode(options)) {
            auto result = configure_click_focus(context, options);
            if (result.is_err())
                return Err(result.unwrap_err());
        }
        node.options = options;
        return Ok(empty {});
    }
};

struct ClickableModifier {
    struct Node {
        static constexpr bool hit_test_at_modifier = true;
        ButtonState button;
        ButtonOptions options;
        ButtonClickSlot slot;
        bool attached {};

        auto attach(BehaviorContext &context, rstd::rc::Weak<Node> receiver) -> ComposeResult<EffectLease> {
            auto connected = button.bind_clicked(context.document().bindings(), receiver, [](Node &node, EventContext &event, const ClickEvent &click) {
                node.slot.invoke(event, click);
            });
            if (connected.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(UiError::Limit)));
            auto result = configure_click_focus(context, options);
            if (result.is_err())
                return Err(result.unwrap_err());
            slot.binding = Some(connected.unwrap());
            slot.action = context.document().bindings().make();
            attached = true;
            return Ok(EffectLease([&input = context.session().input(), target = context.target(), role = context.role(), receiver] {
                input.clear_modifier_focus_target(target, role);
                if (auto node = receiver.upgrade()) {
                    auto &state = *node->get();
                    state.slot.action.disconnect();
                    state.slot.binding = None();
                    state.attached = false;
                }
            }));
        }
        void handle(EventContext &context, const RoutedEvent &event) { button.handle(context, event); }
    };
    ClickAction clicked;
    ButtonOptions options;
    rstd::source_location source;

    auto create() const -> ComposeResult<Node> {
        return Ok(Node { ButtonState({}, options), options, { .callback = clicked, .source = source } });
    }
    auto update(Node &node, BehaviorContext &context) const -> ComposeResult<empty> {
        if (node.attached && focus_mode(node.options) != focus_mode(options)) {
            auto result = configure_click_focus(context, options);
            if (result.is_err())
                return Err(result.unwrap_err());
        }
        node.button.configure_prepared({}, options, {}, 0);
        node.options = options;
        node.slot.callback = clicked;
        node.slot.source = source;
        node.slot.signal = context.signal();
        if (auto owner = node.slot.signal.upgrade())
            node.slot.revision = owner->get()->committed_revision;
        return Ok(empty {});
    }
};
} // namespace detail
} // namespace vui::compose

namespace rstd {
template <>
struct Impl<vui::Behavior, vui::compose::detail::NativeButtonModifier::Node>
    : ImplBase<vui::compose::detail::NativeButtonModifier::Node> {
    void handle(vui::EventContext &context, const vui::RoutedEvent &event) { self().handle(context, event); }
};
template <>
struct Impl<vui::DrawModifier, vui::compose::detail::NativeButtonModifier::Node>
    : ImplBase<vui::compose::detail::NativeButtonModifier::Node> {
    auto draw(vui::ModifierDrawContext &context) -> Result<empty, vui::UiError> { return self().draw(context); }
};
template <>
struct Impl<vui::Behavior, vui::compose::detail::ClickableModifier::Node>
    : ImplBase<vui::compose::detail::ClickableModifier::Node> {
    void handle(vui::EventContext &context, const vui::RoutedEvent &event) { self().handle(context, event); }
};
} // namespace rstd

namespace vui::compose {
auto detail::ordered_button(Element content, ClickAction clicked, ButtonStyle appearance, ButtonOptions options,
                            rstd::source_location source) -> Element {
    Vec<Element> children;
    children.push(rstd::move(content));
    return element(ButtonElement { rstd::move(clicked), appearance, options, true }, rstd::move(children), source)
        .behavior(NativeButtonModifier { appearance, options });
}

auto detail::clickable(ClickAction clicked, ButtonOptions options, rstd::source_location source) -> Modifier {
    options.appearance = ButtonAppearance::Custom;
    const auto actions = Button::default_semantics(options.activation_enabled).actions;
    return Modifier {}.then(ClickableModifier { rstd::move(clicked), options, source }).then(semantics({ .actions = actions, .merge_descendants = true }));
}

void ButtonClickSlot::invoke(EventContext &event, const ClickEvent &click) {
    auto owner = signal.upgrade();
    if (!owner || owner->get()->closed || !callback)
        return;
    ActionContext context(event, click.target, action.guard());
    auto result = (*callback)(context, click);
    if (result.is_err()) {
        auto error = result.unwrap_err();
        error.stage = ComposeStage::Action;
        error.node = Some(UiId(click.target));
        if (!error.source.line())
            error.source = source;
        owner->get()->report(rstd::move(error), Some(Serial(revision)));
    }
}

auto on_text_field_menu(Element field, TextFieldMenuAction requested) -> Element {
    return rstd::move(field).behavior(EditMenuBehavior { rstd::move(requested) });
}

auto BasicTextFieldOptions::with_input(TextFieldInputOptions input) && -> BasicTextFieldOptions {
    secure = input.secure;
    propagate_escape = input.propagate_escape;
    obfuscation = input.obfuscation;
    select_all_on_focus = input.select_all_on_focus;
    blur_on_submit = input.blur_on_submit;
    blur_on_cancel = input.blur_on_cancel;
    wheel_scroll = input.wheel_scroll;
    submit_on_enter = input.submit_on_enter;
    return rstd::move(*this);
}

auto basic_text_field(const TextEdit &model, BasicTextFieldOptions options, rstd::source_location source) -> Element {
    return focusable(element(BasicTextFieldElement { rstd::rc::make_rc<BasicTextFieldConfig>(model, rstd::move(options)) },
                             {},
                             source));
}

auto ButtonElement::prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style)
    -> ComposeResult<UiNodeRef> {
    auto runtime = context.runtime<ButtonClickSlot>(
        []() -> ComposeResult<Rc<ButtonClickSlot>> {
            return Ok(rstd::rc::make_rc<ButtonClickSlot>());
        });
    if (runtime.is_err())
        return Err(runtime.unwrap_err());
    auto slot = runtime.unwrap();
    auto prepared = Button::prepare(context.document(), context.edit(), previous, style, appearance, options, context.previous_style(), positioned_input);
    if (prepared.is_err())
        return Err(ComposeError(ComposeStage::Prepare, prepared.unwrap_err().ui));
    auto node = prepared.unwrap();
    if (context.created()) {
        slot.get()->signal = context.signal();
        auto weak = slot.downgrade();
        auto connected = Button::prepare_clicked(
            context.document(),
            context.edit(),
            node,
            [weak](EventContext &event, const ClickEvent &click) {
                if (auto value = weak.upgrade())
                    value->get()->invoke(event, click);
            });
        if (connected.is_err())
            return Err(ComposeError(ComposeStage::Prepare, connected.unwrap_err().ui));
        slot.get()->binding = Some(connected.unwrap());
    }
    if (!positioned_input)
        context.behavior<ButtonState>(node);
    const auto *existing = previous ? context.document().state<ButtonState>(*previous) : nullptr;
    if (context.first_activation() || (existing && existing->activation_enabled() != options.activation_enabled)) {
        context.on_commit([target = context.target(), enabled = options.activation_enabled](CommittedContext &context) -> ComposeResult<empty> {
            auto id = context.resolve(target);
            if (id.is_err())
                return Err(id.unwrap_err());
            auto described = context.session().semantics().set_default(*id, Button::default_semantics(enabled));
            if (described.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(described.unwrap_err())));
            return Ok(empty {});
        });
    }
    auto action = context.document().bindings().make();
    context.on_commit([slot, callback = clicked, action = rstd::move(action), source = context.source()](CommittedContext &) mutable -> ComposeResult<empty> {
        slot.get()->action = rstd::move(action);
        slot.get()->source = source;
        auto owner = slot.get()->signal.upgrade();
        if (owner.is_some())
            slot.get()->revision = owner->get()->committed_revision;
        slot.get()->callback = rstd::move(callback);
        return Ok(empty {});
    });
    return Ok(node);
}

auto ScrollElement::prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style)
    -> ComposeResult<UiNodeRef> {
    auto made =
        ScrollView::prepare(context.document(), context.edit(), previous, style, scroll, context.previous_style());
    if (made.is_err())
        return Err(ComposeError(ComposeStage::Prepare, Some(made.unwrap_err())));
    auto prepared = made.unwrap();
    context.on_prepared([prepared, scroll = scroll](UiDocument::PreparedEdit &edit) -> ComposeResult<empty> {
        auto result = ScrollView::prepare_state(edit, prepared, scroll);
        return result.is_ok()
                   ? ComposeResult<empty>(Ok(empty {}))
                   : ComposeResult<empty>(Err(ComposeError(ComposeStage::Prepare, Some(result.unwrap_err()))));
    });
    context.behavior<vui::ScrollState>(prepared.node);
    auto target = context.target();
    auto lifetime = context.document().lifetime();
    auto document = &context.document();
    context.on_mount([target, lifetime, document](CommittedContext &context) -> ComposeResult<EffectLease> {
        auto id = context.resolve(target);
        if (id.is_err())
            return Err(id.unwrap_err());
        auto connected = ScrollView::connect(context.session(), id.unwrap());
        if (connected.is_err())
            return Err(ComposeError(ComposeStage::Effect, connected.unwrap_err().ui));
        return Ok(EffectLease([target, lifetime, document] {
            auto id = target.id();
            if (lifetime.alive() && id.is_ok() && document->valid(id.unwrap()))
                ScrollView::stop(*document, id.unwrap());
        }));
    });
    if (prepared.changed)
        context.on_commit([target](CommittedContext &context) -> ComposeResult<empty> {
            auto id = context.resolve(target);
            if (id.is_err())
                return Err(id.unwrap_err());
            auto configured = ScrollView::finish_configuration(context.session().document(), id.unwrap());
            if (configured.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(configured.unwrap_err())));
            return Ok(empty {});
        });
    return Ok(prepared.node);
}

auto scroll_view(Element content, ScrollStyle scroll, rstd::source_location source) -> Element {
    Vec<Element> children;
    children.push(rstd::move(content));
    auto viewport = native(LayoutKind::Viewport, rstd::move(children));
    Vec<Element> nodes;
    nodes.push(rstd::move(viewport));
    return focus_group(element(ScrollElement { scroll }, rstd::move(nodes), source));
}

auto bind_saveable_scroll(Key key, NodeRef viewport, SaveableScrollOptions options, CallSite site)
    -> vui::state::Value<bool> {
    auto *scope = compiler::context(site);
    auto group = scope->group(rstd::move(key), site.id, site.source);
    const auto saved = require(scope->saved_state(scope->slot(Key { 1 }), Point {}), site.source);
    const auto scrolled = require(scope->state(scope->slot(Key { 2 }), false), site.source);
    const auto keys = EffectKeys { viewport, options.content_ready, options.write };
    require(scope->effect(
                scope->slot(Key { 3 }),
                keys,
                [viewport, saved, scrolled, options](CommittedContext &context) -> ComposeResult<EffectLease> {
                    auto resolved = context.resolve(viewport);
                    if (!resolved)
                        return Err(resolved.unwrap_err());
                    auto &document = context.session().document();
                    auto lease = document.bindings().make();
                    const auto id = resolved.unwrap();
                    auto snapshot = vui::state::read(saved.value());
                    const auto restore = snapshot && options.content_ready ? snapshot->value() : Point {};
                    auto bound = ScrollView::on_metrics_changed(
                        document,
                        id,
                        [saved, scrolled, options, &document, id, guard = lease.guard(), restore = Some(Point(restore))](ViewportMetrics metrics) mutable {
                            if (metrics.viewport.width <= 0 || metrics.viewport.height <= 0)
                                return;
                            const auto constrain = [&](Point point) {
                                return Point { rstd::cmp::min(rstd::cmp::max(Scalar(0), point.x), metrics.maximum.x),
                                               rstd::cmp::min(rstd::cmp::max(Scalar(0), point.y), metrics.maximum.y) };
                            };
                            const auto position = constrain(metrics.offset);
                            const auto remember = [saved, scrolled, options](Point point) {
                                const auto away = point.x > 0 || point.y > 0;
                                (void)scrolled.set(away);
                                if (options.content_ready && options.write)
                                    (void)saved.set(point);
                            };
                            if (auto initial = restore.take();
                                initial && constrain(*initial) != position && options.content_ready) {
                                const auto target = constrain(*initial);
                                auto queued = document.defer(
                                    id,
                                    guard,
                                    [id, target, remember](UiDocument &doc) -> Result<empty, UiError> {
                                        auto placed = ScrollView::set_offset(doc, id, target);
                                        if (placed.is_ok())
                                            remember(target);
                                        return placed;
                                    });
                                if (queued.is_ok())
                                    return;
                            }
                            remember(position);
                        });
                    if (!bound)
                        return Err(ComposeError(ComposeStage::Effect, Some(bound.unwrap_err())));
                    return Ok(EffectLease([lease = rstd::move(lease), binding = bound.unwrap()]() mutable {
                        binding.disconnect();
                        lease.disconnect();
                    }));
                },
                site.source),
            site.source);
    return scrolled.value();
}

auto ScrollbarElement::prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style)
    -> ComposeResult<UiNodeRef> {
    if (!options.valid())
        return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
    style.focusable = true;
    const auto created = previous.is_none();
    auto node = created ? context.edit().create(LayoutKind::Stack, style) : context.edit().existing(*previous);
    if (auto before = context.previous_style(); before.is_some()) {
        before->focusable = true;
        context.edit().style(node, NodeStylePatch::difference(*before, style));
    } else
        context.edit().style(node, style);
    auto thumb = rstd::rc::make_rc<UiId>();
    context.on_prepared([node, thumb, created, options = options, &session = context.session()](UiDocument::PreparedEdit &edit) mutable -> ComposeResult<empty> {
        auto children = edit.children(node);
        if (children.len() != usize(1))
            return Err(ComposeError(ComposeStage::Prepare, Some(UiError::MissingChild)));
        *thumb.get() = children[usize()];
        if (created) {
            auto stored = edit.state(node, ScrollbarState(session, *thumb, options));
            if (stored.is_err())
                return Err(ComposeError(ComposeStage::Prepare, Some(stored.unwrap_err())));
        }
        return Ok(empty {});
    });
    context.behavior<ScrollbarState>(node);
    auto target = context.target();
    context.on_commit([target, thumb, first = context.first_activation(), options = options](CommittedContext &committed) -> ComposeResult<empty> {
        auto id = committed.resolve(target);
        if (id.is_err())
            return Err(id.unwrap_err());
        auto &ui = committed.session().document();
        auto state = ui.state<ScrollbarState>(*id);
        if (!state)
            return Err(ComposeError(ComposeStage::Effect, Some(UiError::InvalidId)));
        auto configured = state->configure(*id, *thumb, options);
        if (first && configured.is_ok())
            configured = state->connect(*id);
        if (configured.is_err()) {
            auto failure = configured.unwrap_err();
            ComposeError error(ComposeStage::Effect, failure.ui);
            error.input = failure.input;
            return Err(error);
        }
        return Ok(empty {});
    });
    return Ok(node);
}

auto scrollbar(Element thumb, ScrollbarOptions options, rstd::source_location source) -> Element {
    Vec<Element> children;
    children.push(rstd::move(thumb));
    return element(ScrollbarElement { options }, rstd::move(children), source);
}
} // namespace vui::compose
