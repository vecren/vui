module vui.controls;
import :text_field;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {
namespace {
constexpr auto secure_mask = "\u2022"_str;
constexpr auto secure_mask_width = Index(secure_mask->len().to_primitive());
}

auto TextFieldStyle::valid() const -> bool {
    return format.valid() && text.valid() && placeholder.valid() && selection.valid() && caret.valid() &&
           composition.valid() && effects.valid() && finite(caret_width) && caret_width > 0 &&
           finite(caret_blink_rate) && caret_blink_rate >= 0 &&
           (caret_blink_rate == 0 ||
            (.5e9 / caret_blink_rate >= 1 && .5e9 / caret_blink_rate <= Scalar(~Serial {} / 2)));
}

auto TextFieldState::caret_visible() const -> bool {
    return focused_ && !options_.read_only && caret_visible_ &&
           (!displayed_.composing || displayed_.preedit_cursor.is_none() || displayed_.preedit_cursor->visible) &&
           (caret_with_selection_ || displayed_.composing ||
            displayed_.selection.anchor == displayed_.selection.cursor);
}

void TextFieldState::reset_blink() {
    if (!caret_visible_ && focused_ && session_)
        session_->document().invalidate_paint(id_).unwrap();
    caret_visible_ = true;
    blink_started_ = session_ ? session_->document().animation_sample_time() : None<Serial>();
    if (motion_.binding.alive())
        session_->motion().request(motion_.id).unwrap();
}

void TextFieldState::finish_focus(bool blur) {
    if (!blur || session_->input().focused() != Some(id_))
        return;
    auto result = session_->input().request_focus(None<UiId>());
    if (result.is_err())
        error_ = Some(TextFieldError { .input = Some(result.unwrap_err()) });
}

auto TextFieldState::sample_blink(UiId id, MotionContext &context) -> Result<MotionStatus, MotionError> {
    if (!focused_ || options_.read_only || session_->input().focused() != Some(id) || caret_blink_rate_ == 0 ||
        (!caret_with_selection_ && !displayed_.composing && displayed_.selection.anchor != displayed_.selection.cursor))
        return Ok(MotionStatus::Idle);
    auto now = context.now_ns();
    if (blink_started_.is_none() || now < *blink_started_)
        blink_started_ = Some(Serial(now));
    auto half = Serial(.5e9 / caret_blink_rate_);
    auto elapsed = now - *blink_started_;
    auto visible = (elapsed / half) % 2 == 0;
    if (visible != caret_visible_) {
        caret_visible_ = visible;
        if (session_->document().invalidate_paint(id).is_err())
            return Err(MotionError::Unavailable);
    }
    auto wait = half - elapsed % half;
    if (wait > ~Serial {} - now)
        return Ok(MotionStatus::Idle);
    context.request_tick(now + wait).unwrap();
    return Ok(MotionStatus::Running);
}

void TextFieldState::reset_native(EventContext &context, bool composing) {
    if (!composing)
        return;
    auto result = context.restart_text_input();
    if (result.is_err())
        error_ = Some(TextFieldError { .input = Some(result.unwrap_err()) });
    else
        reset_requested_ = true;
}

void TextFieldState::notify_edited(EventContext &context, const TextBoundaries &previous) {
    auto current = edit_.state();
    if (current.is_err()) {
        error_ = Some(TextFieldError { .edit = Some(current.unwrap_err()) });
        return;
    }
    if (current->text != previous)
        edited_.emit(context, *current).unwrap();
}

auto TextFieldState::layout_index(Index index, TextBoundaryBias bias) const -> Index {
    if (!obscured())
        return projection_ ? projection_->layout_index(index, bias) : index;
    const auto boundaries = displayed_.display.graphemes();
    usize low {}, high = boundaries.len();
    while (low < high) {
        const auto mid = (low + high) / usize(2);
        if (boundaries[mid] < index)
            low = mid + usize(1);
        else
            high = mid;
    }
    if (bias == TextBoundaryBias::Before && boundaries[low] != index)
        --low;
    return Index(low.to_primitive()) * secure_mask_width;
}

auto TextFieldState::committed_index(Index index) const -> Result<Index, TextError> {
    if (obscured()) {
        const auto ordinal = usize(index / secure_mask_width);
        const auto boundaries = displayed_.display.graphemes();
        if (index % secure_mask_width || ordinal >= boundaries.len())
            return Err(TextError::InvalidIndex);
        index = boundaries[ordinal];
    } else if (projection_) {
        index = projection_->source_index(index);
    }
    return displayed_.committed_index(index);
}

auto TextFieldState::hit(Point point) -> Option<Index> {
    if (placement_.is_none())
        return None();
    auto found = placement_->layout.hit_grapheme({ point.x - origin_.x, point.y - origin_.y });
    if (found.is_err())
        return None();
    caret_affinity_ = found->affinity;
    auto committed = committed_index(found->byte_index);
    return committed.is_ok() ? Some(committed.unwrap()) : None<Index>();
}

auto TextFieldState::visible_lines() const -> TextFieldLines {
    if (!placement_ || options_.secure || content_clip_.height <= 0)
        return {};
    const auto lines = placement_->layout.lines();
    const auto top = content_clip_.y - origin_.y;
    usize first {}, end = lines.len();
    while (first < end) {
        auto mid = first + (end - first) / usize(2);
        auto box = lines[mid].logical;
        if (box.y + box.height <= top)
            first = mid + usize(1);
        else
            end = mid;
    }
    while (end < lines.len() && lines[end].logical.y < top + content_clip_.height)
        ++end;
    return { placement_->layout, first, end - first, origin_.y };
}

void TextFieldState::scroll_wheel(EventContext &context, ScrollUnit unit) {
    if (!options_.wheel_scroll || edit_.options().single_line || !placement_)
        return;
    const auto remaining = context.scroll_remaining();
    const auto step = unit == ScrollUnit::Lines ? 3 * rstd::cmp::max(Scalar(5), line_height_) : Scalar(1);
    const auto scroll_axis = [step](Scalar &offset, Scalar amount, Scalar low, Scalar high) {
        if (!amount)
            return Scalar(0);
        const auto limit = amount > 0 ? high : low;
        const auto available = (limit - offset) / step;
        if (amount > 0 ? amount >= available : amount <= available) {
            offset = limit;
            return available;
        }
        offset += amount * step;
        return amount;
    };
    Point next = offset_;
    const Point consumed { scroll_axis(next.x, remaining.x, minimum_x_, maximum_offset_.x),
                           scroll_axis(next.y, remaining.y, 0, maximum_offset_.y) };
    if (next == offset_)
        return;
    context.consume_scroll(consumed).unwrap();
    if (context.scroll_remaining() == Point {})
        context.prevent_default();
    offset_ = next;
    follow_caret_ = false;
    context.document().invalidate_placement(id_).unwrap();
}

void TextFieldState::end_selection_drag() {
    pointer_ = None();
    drag_position_ = None();
    selection_scroll_ = {};
}

auto TextFieldState::SelectionScroll::sample(MotionContext &context, FrameTiming) -> Result<MotionStatus, MotionError> {
    auto field = session.document().state<TextFieldState>(id);
    if (!field || field->selection_scroll_.get() != this)
        return Ok(MotionStatus::Finished);
    // The first sample shares the frame that already scrolled.
    if (started)
        field->queue_selection_scroll();
    started = true;
    context.request_frame().unwrap();
    return Ok(MotionStatus::Running);
}

void TextFieldState::queue_selection_scroll() {
    if (selection_scroll_pending_)
        return;
    // Reveal needs the settled layout and must run outside pointer and motion dispatch.
    auto queued = session_->defer_after_input([session = session_, id = id_] {
        auto field = session->document().state<TextFieldState>(id);
        if (!field)
            return false;
        field->selection_scroll_pending_ = false;
        return field->scroll_selection();
    });
    if (queued.is_err()) {
        error_ = Some(TextFieldError { .ui = Some(queued.unwrap_err()) });
        selection_scroll_ = {};
        return;
    }
    selection_scroll_pending_ = true;
}

auto TextFieldState::scroll_selection() -> bool {
    auto scroll = rstd::move(selection_scroll_);
    if (!drag_position_ || !pointer_ || !focused_ ||
        session_->input().captured(pointer_->pointer, pointer_->device) != Some(id_))
        return false;
    auto snapshot = session_->input().snapshot();
    if (!snapshot)
        return false;
    auto transform = snapshot->local_to_surface(id_);
    if (transform.is_err())
        return false;
    auto inverse = transform->inverse();
    if (!inverse)
        return false;
    auto local = inverse->map(*drag_position_);
    const auto &node = *snapshot->get(id_);
    auto position = node.content_position(local);
    if (!position)
        return false;
    bool changed {};
    if (scroll) {
        auto at = hit(*position);
        if (at && *at != displayed_.selection.cursor)
            changed = accept(edit_.select({ displayed_.selection.anchor, *at }));
    }

    // Include the nearest point on the selectable when dragging beyond its bounds.
    const auto bounds = node.layout_bounds;
    const auto left = rstd::cmp::min(local.x, bounds.x + bounds.width);
    const auto top = rstd::cmp::min(local.y, bounds.y + bounds.height);
    Rect region { left, top, rstd::cmp::max(local.x, bounds.x) - left, rstd::cmp::max(local.y, bounds.y) - top };
    auto reveal = session_->document().bring_into_view(*snapshot, id_, Some(region));
    if (reveal.is_err()) {
        error_ = Some(TextFieldError { .ui = Some(reveal.unwrap_err()) });
        return changed;
    }
    if (!reveal->scrolled_viewports)
        return changed;
    if (!scroll) {
        scroll = rstd::rc::make_rc<SelectionScroll>(*session_, id_);
        auto bound = session_->motion().bind(scroll.downgrade(), { .notify_end = false });
        if (bound.is_err()) {
            error_ = Some(TextFieldError { .ui = Some(UiError::Limit) });
            return true;
        }
        scroll.get()->motion = rstd::move(bound).unwrap();
    }
    selection_scroll_ = rstd::move(scroll);
    return true;
}

auto TextFieldState::range_boxes(TextRange range) const -> Vec<TextRangeBox> {
    if (range.start == range.end || !placement_)
        return {};
    const auto &layout = placement_->layout;
    auto start = layout_index(range.start, TextBoundaryBias::Before);
    auto end = layout_index(range.end, TextBoundaryBias::After);
    if (!obscured()) {
        start = layout.boundaries().snap(start, TextBoundaryBias::Before).unwrap();
        end = layout.boundaries().snap(end, TextBoundaryBias::After).unwrap();
    }
    auto boxes = layout.range_boxes({ start, end });
    if (boxes.is_err())
        return {};
    return rstd::move(boxes).unwrap();
}

auto TextFieldState::move_in_lines(Key key, const TextEditState &value, bool extend) -> bool {
    if (!placement_)
        return false;
    const auto &layout = placement_->layout;
    const auto lines = layout.lines();
    const auto caret = layout.caret_grapheme(layout_index(displayed_.caret), caret_affinity_);
    if (caret.is_err())
        return false;
    const auto y = caret->bounds.y + caret->bounds.height / 2;
    usize current {};
    while (current + usize(1) < lines.len() && y >= lines[current + usize(1)].logical.y)
        ++current;
    Index cursor {};
    if (key == Key::Home || key == Key::End) {
        vertical_cursor_x_ = None();
        const auto &line = lines[current];
        const auto index = key == Key::Home ? line.byte_start : line.byte_end;
        cursor = layout.boundaries()
                     .snap(index, key == Key::Home ? TextBoundaryBias::After : TextBoundaryBias::Before)
                     .unwrap();
        caret_affinity_ = key == Key::Home ? TextAffinity::Downstream : TextAffinity::Upstream;
    } else {
        if (!vertical_cursor_x_)
            vertical_cursor_x_ = Some(Scalar(caret->bounds.x));
        if ((key == Key::Up && current == usize()) || (key == Key::Down && current + usize(1) == lines.len()))
            return false;
        const auto &line = lines[key == Key::Up ? current - usize(1) : current + usize(1)];
        const auto found = layout.hit_grapheme({ *vertical_cursor_x_, line.logical.y + line.logical.height / 2 });
        if (found.is_err())
            return false;
        cursor = found->byte_index;
        caret_affinity_ = found->affinity;
    }
    auto committed = committed_index(cursor);
    if (committed.is_err())
        return false;
    // A visual affinity change can move the caret at the same byte offset.
    follow_caret_ = true;
    session_->document().invalidate_layout(id_).unwrap();
    return accept(edit_.select({ extend ? value.selection.anchor : *committed, *committed }));
}

auto TextFieldState::describe() -> Result<empty, UiError> {
    return session_->semantics().set_default(
        id_,
        { .role = SemanticsRole::TextField,
          .label = semantic_label_.clone(),
          .value = options_.secure ? String {} : String::make(displayed_.text.text()),
          .actions = semantics_action_mask(SemanticsAction::Focus),
          .merge_descendants = true,
          .password = options_.secure });
}

auto TextFieldState::show_colors() -> Result<empty, UiError> {
    const auto &output = projection_ ? projection_->text() : displayed_.display;
    const bool applicable = !options_.secure && !displayed_.composing && output == displayed_.text &&
                            colors_.matches(output.text());
    return session_->document().set_text_colors(label_, applicable ? colors_ : TextColors {});
}

auto TextFieldState::show_text() -> Result<empty, UiError> {
    auto &ui = session_->document();
    projection_ = None();
    if (!options_.secure && edit_.options().output_transform) {
        auto projection = edit_.display_projection(displayed_.display);
        if (projection.is_ok())
            projection_ = Some(projection.unwrap());
    }
    const auto write = [&]() -> Result<empty, UiError> {
        if (!obscured())
            return ui.set_text(label_, projection_ ? projection_->text() : displayed_.display);
        const auto count = displayed_.display.graphemes().len() - usize(1);
        auto masked = String::with_capacity(count * usize(secure_mask_width));
        for (usize i {}; i < count; ++i)
            masked.push_str(secure_mask);
        return ui.set_text(label_, masked.as_str());
    };
    auto written = write();
    if (written.is_err())
        return written;
    auto colored = show_colors();
    if (colored.is_err())
        return colored;
    return ui.set_visible(placeholder_, displayed_.display.text()->is_empty());
}

void TextFieldState::update_surrounding(const TextEditState &value, bool resend) {
    if (options_.secure)
        return;
    TextInputComposition composition;
    if (value.composing && value.display_selection) {
        composition = {
            { TextBoundaries(value.display), value.display_selection->anchor, value.display_selection->cursor },
            value.composition.start,
            value.composition.end
        };
    }
    auto surrounding = session_->input().set_text_input_surrounding(
        id_,
        { TextBoundaries(value.text), value.selection.anchor, value.selection.cursor },
        native_commit_ && !resend ? TextChangeCause::InputMethod : TextChangeCause::Other,
        rstd::move(composition),
        resend);
    if (surrounding.is_err())
        error_ = Some(TextFieldError { .input = Some(surrounding.unwrap_err()) });
}

auto TextFieldState::bind(UiSession &session, UiId id) -> Result<empty, TextFieldError> {
    if (!options_.valid_for(edit_.options()))
        return Err(TextFieldError { .ui = Some(UiError::InvalidValue) });
    auto initial = edit_.state();
    if (initial.is_err())
        return Err(TextFieldError { .edit = Some(initial.unwrap_err()) });
    displayed_ = initial.unwrap();
    session_ = &session;
    id_ = id;
    auto input_action = session.document().set_text_input_action(id, options_.input_action);
    if (input_action.is_err())
        return Err(TextFieldError { .ui = Some(input_action.unwrap_err()) });
    if (options_.secure) {
        auto privacy = session.input().set_text_input_secure(id, true);
        if (privacy.is_err())
            return Err(TextFieldError { .input = Some(privacy.unwrap_err()) });
    }
    auto described = describe();
    if (described.is_err())
        return Err(TextFieldError { .ui = Some(described.unwrap_err()) });
    auto shown = show_text();
    if (shown.is_err())
        return Err(TextFieldError { .ui = Some(shown.unwrap_err()) });
    if (caret_blink_rate_ > 0) {
        blink_ = rstd::rc::make_rc<Blink>(session, id);
        auto bound = session.motion().bind(blink_.downgrade());
        if (bound.is_err())
            return Err(TextFieldError { .ui = Some(UiError::Limit) });
        motion_ = rstd::move(bound).unwrap();
    }
    return observe();
}

auto TextFieldState::observe() -> Result<empty, TextFieldError> {
    auto router = &session_->input();
    auto id = id_;
    auto result = session_->state_bindings().watch(
        edit_.value(),
        [id, router](StateUpdateContext &context, const TextEditState &value) -> Result<empty, UiError> {
            auto &ui = context.document();
            auto field = ui.state<TextFieldState>(id);
            if (!field)
                return Ok(empty {});
            if (field->displayed_.composing && !value.composing && !field->native_commit_ && !field->reset_requested_ &&
                !field->options_.read_only && router->text_input_client() == Some(id)) {
                auto reset = router->restart_text_input(id);
                if (reset.is_err())
                    field->error_ = Some(TextFieldError { .input = Some(reset.unwrap_err()) });
            }
            field->update_surrounding(value);
            field->native_commit_ = field->reset_requested_ = false;
            const bool text_changed = field->displayed_.text != value.text;
            const bool display_changed = field->displayed_.display != value.display;
            const bool composing_changed = field->displayed_.composing != value.composing;
            if (text_changed || display_changed || field->displayed_.caret != value.caret ||
                field->displayed_.selection != value.selection)
                field->follow_caret_ = true;
            field->displayed_ = value;
            if (text_changed) {
                field->vertical_cursor_x_ = None();
                field->caret_affinity_ = TextAffinity::Downstream;
            }
            if (text_changed && !field->options_.secure) {
                auto described = field->describe();
                if (described.is_err())
                    return described;
            }
            field->reset_blink();
            if (display_changed) {
                auto shown = field->show_text();
                if (shown.is_err())
                    return shown;
            } else if (composing_changed && !field->colors_.spans().is_empty()) {
                auto colored = field->show_colors();
                if (colored.is_err())
                    return colored;
            }
            return ui.invalidate_layout(id);
        });
    if (result.is_err())
        return Err(TextFieldError { .ui = result.unwrap_err().ui, .state = result.unwrap_err().state });
    binding_ = Some(rstd::move(result).unwrap());
    return Ok(empty {});
}

auto TextFieldState::set_read_only(bool read_only) -> Result<empty, TextFieldError> {
    if (!session_)
        return Err(TextFieldError { .ui = Some(UiError::InvalidId) });
    if (options_.read_only == read_only)
        return Ok(empty {});
    if (read_only) {
        paste_request_ = None();
        paste_version_ = None();
        if (write_cut_) {
            write_request_ = None();
            write_version_ = None();
        }
        auto cancelled = edit_.cancel_composition();
        if (cancelled.is_err())
            return Err(TextFieldError { .edit = Some(cancelled.unwrap_err()) });
    }
    options_.read_only = read_only;
    reset_blink();
    auto changed = session_->document().invalidate_layout(id_);
    if (changed.is_err())
        return Err(TextFieldError { .ui = Some(changed.unwrap_err()) });
    return Ok(empty {});
}

auto TextFieldState::configure_style(TextFieldStyle appearance, ref<str> placeholder, TextFieldOptions options)
    -> Result<empty, TextFieldError> {
    auto &ui = session_->document();
    auto checked = [](Result<empty, UiError> result) -> Result<empty, TextFieldError> {
        return result.is_err() ? Result<empty, TextFieldError>(Err(TextFieldError { .ui = Some(result.unwrap_err()) }))
                               : Result<empty, TextFieldError>(Ok(empty {}));
    };
    for (auto node : { label_, placeholder_ }) {
        auto formatted = checked(ui.set_text_format(node, appearance.format));
        if (formatted.is_err())
            return formatted;
        auto effects = checked(ui.set_text_effects(node, appearance.effects));
        if (effects.is_err())
            return effects;
    }
    for (auto result :
         { ui.set_text_color(label_, appearance.text), ui.set_text_color(placeholder_, appearance.placeholder), ui.set_text(placeholder_, placeholder) })
        if (result.is_err())
            return checked(result);
    const bool layout_changed = options_.min_lines != options.min_lines || options_.max_lines != options.max_lines ||
                                caret_width_ != appearance.caret_width || (!options.wheel_scroll && !follow_caret_);
    const bool paint_changed = selection_color_ != appearance.selection || caret_color_ != appearance.caret ||
                               composition_color_ != appearance.composition ||
                               caret_with_selection_ != appearance.caret_with_selection;
    if (appearance.caret_blink_rate > 0 && !motion_.binding.alive()) {
        blink_ = rstd::rc::make_rc<Blink>(*session_, id_);
        auto motion = session_->motion().bind(blink_.downgrade());
        if (motion.is_err())
            return Err(TextFieldError { .ui = Some(UiError::Limit) });
        motion_ = motion.unwrap();
    }
    const bool restart_blink = caret_blink_rate_ != appearance.caret_blink_rate;
    if (auto changed = checked(ui.set_text_input_action(id_, options.input_action)); changed.is_err())
        return changed;
    if (options_.secure != options.secure) {
        auto privacy = session_->input().set_text_input_secure(id_, options.secure);
        if (privacy.is_err())
            return Err(TextFieldError { .input = Some(privacy.unwrap_err()) });
        write_request_ = None();
        write_version_ = None();
        placement_ = None();
        vertical_cursor_x_ = None();
        caret_affinity_ = TextAffinity::Downstream;
    }
    if (auto changed = set_read_only(options.read_only); changed.is_err())
        return changed;
    selection_color_ = appearance.selection;
    caret_color_ = appearance.caret;
    composition_color_ = appearance.composition;
    caret_width_ = appearance.caret_width;
    caret_blink_rate_ = appearance.caret_blink_rate;
    caret_with_selection_ = appearance.caret_with_selection;
    alignment_ = appearance.format.alignment;
    options_ = options;
    if (!options_.wheel_scroll)
        follow_caret_ = true;
    line_height_ = appearance.format.line_height.unwrap_or(appearance.format.size);
    if (restart_blink)
        reset_blink();
    if (layout_changed)
        return checked(ui.invalidate_layout(id_));
    if (paint_changed)
        return checked(ui.invalidate_paint(id_));
    return Ok(empty {});
}

auto TextFieldState::configure(const TextEdit &edit, TextFieldStyle appearance, ref<str> placeholder,
                               TextFieldOptions options, ref<str> semantic_label) -> Result<empty, TextFieldError> {
    const auto edit_options = edit.options();
    if (!appearance.valid() || !options.valid_for(edit_options) ||
        (edit_options.single_line && appearance.format.wrap != TextWrap::None))
        return Err(TextFieldError { .ui = Some(UiError::InvalidValue) });
    const bool secure_changed = options_.secure != options.secure;
    if (secure_changed || options_.read_only != options.read_only || !edit_.same_instance(edit))
        menu_ = {};
    const bool obfuscation_changed =
        obscured() != (options.secure && options.obfuscation == TextObfuscationMode::Hidden);
    const bool label_changed = semantic_label_ != semantic_label;
    const bool colors_changed = colors_ != appearance.colors;
    auto configured = configure_style(appearance, placeholder, options);
    if (configured.is_err())
        return configured;
    colors_ = rstd::move(appearance.colors);
    if (label_changed)
        semantic_label_ = String::make(semantic_label);
    if (edit_.same_instance(edit)) {
        if (label_changed || secure_changed) {
            auto described = describe();
            if (described.is_err())
                return Err(TextFieldError { .ui = Some(described.unwrap_err()) });
        }
        if (obfuscation_changed || secure_changed) {
            placement_ = None();
            caret_affinity_ = TextAffinity::Downstream;
            vertical_cursor_x_ = None();
            auto shown = show_text();
            if (shown.is_err())
                return Err(TextFieldError { .ui = Some(shown.unwrap_err()) });
            auto invalidated = session_->document().invalidate_layout(id_);
            if (invalidated.is_err())
                return Err(TextFieldError { .ui = Some(invalidated.unwrap_err()) });
        } else if (colors_changed) {
            auto colored = show_colors();
            if (colored.is_err())
                return Err(TextFieldError { .ui = Some(colored.unwrap_err()) });
        }
        if (secure_changed)
            update_surrounding(displayed_);
        return Ok(empty {});
    }
    return replace_model(edit);
}

auto TextFieldState::reset_model(ref<str> text) -> Result<empty, TextFieldError> {
    if (!session_)
        return Err(TextFieldError { .ui = Some(UiError::InvalidId) });
    auto fresh = TextEdit::create(text, edit_.options());
    if (fresh.is_err())
        return Err(TextFieldError { .edit = Some(fresh.unwrap_err()) });
    return replace_model(*fresh);
}

auto TextFieldState::replace_model(const TextEdit &edit) -> Result<empty, TextFieldError> {
    auto cancelled = edit_.cancel_composition();
    if (cancelled.is_err())
        return Err(TextFieldError { .edit = Some(cancelled.unwrap_err()) });
    if (session_->input().text_input_client() == Some(id_)) {
        auto restarted = session_->input().restart_text_input(id_);
        if (restarted.is_err())
            return Err(TextFieldError { .input = Some(restarted.unwrap_err()) });
    }
    end_selection_drag();
    binding_ = None();
    edit_ = edit.clone();
    displayed_ = edit_.state().unwrap();
    original_ = focused_ ? Some(TextBoundaries(displayed_.text)) : None<TextBoundaries>();
    paste_request_ = None();
    paste_version_ = None();
    write_request_ = None();
    write_version_ = None();
    offset_ = {};
    follow_caret_ = true;
    vertical_cursor_x_ = None();
    caret_affinity_ = TextAffinity::Downstream;
    auto described = describe();
    if (described.is_err())
        return Err(TextFieldError { .ui = Some(described.unwrap_err()) });
    auto shown = show_text();
    if (shown.is_err())
        return Err(TextFieldError { .ui = Some(shown.unwrap_err()) });
    reset_blink();
    return observe();
}

auto TextFieldState::measure(LayoutMeasureContext &context, LayoutConstraints constraints) -> Result<Size, UiError> {
    Size desired;
    const auto single_line = edit_.options().single_line;
    for (usize i {}; i < context.child_count(); ++i) {
        auto result = context.measure_child(
            i,
            { single_line && alignment_ == TextAlignment::Natural ? None<Scalar>() : constraints.max_width,
              None<Scalar>() });
        if (result.is_err())
            return Err(result.unwrap_err());
        desired.width = rstd::cmp::max(desired.width, result->width);
        desired.height = rstd::cmp::max(desired.height, result->height);
    }
    desired.height = rstd::cmp::max(desired.height, line_height_ * (single_line ? Index(1) : options_.min_lines));
    if (!single_line && options_.max_lines)
        desired.height = rstd::cmp::min(desired.height, line_height_ * options_.max_lines);
    return Ok(desired);
}

auto TextFieldState::arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
    auto text = context.child_text(usize());
    if (text.is_err())
        return Err(text.unwrap_err());
    placement_ = Some(rstd::move(text).unwrap());
    auto caret = placement_->layout.caret_grapheme(layout_index(displayed_.caret), caret_affinity_);
    if (caret.is_err())
        return Err(UiError::TextLayoutFailed);
    auto desired = context.desired_child(usize()).unwrap();
    const auto single_line = edit_.options().single_line;
    const auto logical = placement_->layout.logical_bounds();
    const auto available = rstd::cmp::max(Scalar(0), size.width - caret_width_);
    const auto scroll_caret = [this](Scalar offset, Scalar viewport, Scalar start, Scalar end, Scalar minimum, Scalar maximum) {
        if (follow_caret_) {
            if (end > offset + viewport)
                offset = end - viewport;
            if (start < offset)
                offset = start;
        }
        return rstd::cmp::max(minimum, rstd::cmp::min(offset, maximum));
    };
    const auto x = caret->bounds.x + placement_->origin.x;
    minimum_x_ = rstd::cmp::min(Scalar(0), logical.x + placement_->origin.x);
    maximum_offset_.x = rstd::cmp::max(minimum_x_, logical.x + logical.width + placement_->origin.x - available);
    maximum_offset_.y = single_line ? Scalar(0) : rstd::cmp::max(Scalar(0), desired.height - size.height);
    offset_.x = scroll_caret(offset_.x, available, x, x, minimum_x_, maximum_offset_.x);
    const auto y = caret->bounds.y + placement_->origin.y;
    offset_.y = scroll_caret(offset_.y, size.height, y, y + caret->bounds.height, 0, maximum_offset_.y);
    const auto inset_y = single_line ? rstd::cmp::max(Scalar(0), (size.height - desired.height) / 2) : Scalar(0);
    auto padding = context.style().padding;
    content_clip_ = { padding, padding, size.width, size.height };
    origin_ = { padding - offset_.x + placement_->origin.x, padding + inset_y - offset_.y + placement_->origin.y };
    caret_ = { origin_.x + caret->bounds.x, origin_.y + caret->bounds.y, caret_width_, caret->bounds.height };
    auto selection = displayed_.composing ? TextRange {} : displayed_.selection.range();
    if (displayed_.display_selection)
        selection = displayed_.display_selection->range();
    if (displayed_.composing && displayed_.preedit_selection && displayed_.preedit_selection->end)
        selection = { displayed_.composition.start + displayed_.preedit_selection->start,
                      displayed_.composition.start + *displayed_.preedit_selection->end };
    selection_ = range_boxes(selection);
    underline_ = range_boxes(displayed_.composing ? displayed_.composition : TextRange {});
    for (usize i {}; i < context.child_count(); ++i) {
        const auto child = context.desired_child(i).unwrap();
        const auto x = i == usize() ? -offset_.x : Scalar(0);
        const auto y = i == usize() ? inset_y - offset_.y : inset_y;
        const auto width = single_line ? rstd::cmp::max(size.width, child.width) : size.width;
        auto placed = context.arrange_child(i, { x, y, width, rstd::cmp::max(desired.height, child.height) });
        if (placed.is_err())
            return placed;
    }
    auto area = caret_;
    area.x = rstd::cmp::max(padding, rstd::cmp::min(area.x, padding + available));
    area.y = rstd::cmp::max(padding, rstd::cmp::min(area.y, padding + size.height));
    area.width = rstd::min(area.width, padding + size.width - area.x);
    area.height = rstd::min(area.height, padding + size.height - area.y);
    area.x -= padding;
    area.y -= padding;
    auto input = context.set_text_input_area(options_.read_only ? None<Rect>() : Some(area));
    if (input.is_err())
        return input;
    context.request_paint();
    return Ok(empty {});
}

auto TextFieldState::paint(PaintContext &context) -> Result<empty, UiError> {
    auto &canvas = context.canvas();
    canvas.save();
    canvas.clip(Shape::rectangle(content_clip_));
    if (focused_ || menu_.get())
        for (const auto &box : selection_)
            canvas.rect({ origin_.x + box.bounds.x, origin_.y + box.bounds.y, box.bounds.width, box.bounds.height },
                        selection_color_);
    context.children();
    if (focused_)
        for (const auto &box : underline_)
            canvas.rect(
                { origin_.x + box.bounds.x, origin_.y + box.bounds.y + box.bounds.height - 1, box.bounds.width, 1 },
                composition_color_);
    if (caret_visible())
        canvas.rect(caret_, caret_color_);
    canvas.restore();
    return Ok(empty {});
}

auto TextFieldMenu::choose(TextFieldCommand command) const -> bool {
    auto pending = pending_.upgrade();
    if (!pending || (*pending)->command)
        return false;
    switch (command) {
    case TextFieldCommand::Cut:
    case TextFieldCommand::Copy:
        return false;
    case TextFieldCommand::DeleteSelection:
        if (!copy_text.get() || !paste)
            return false;
        break;
    case TextFieldCommand::Paste:
        if (!paste)
            return false;
        break;
    case TextFieldCommand::SelectAll:
        if (!select_all)
            return false;
        break;
    }
    pending->get()->command = Some(command);
    return true;
}

auto TextFieldState::open_menu(EventContext &context, const ContextMenuRequest &request, bool select_word) -> Option<TextFieldMenu> {
    auto value = edit_.state();
    if (!value || value->composing || (pointer_ && !select_word))
        return None();
    if (!focused_ && context.focus().is_err())
        return None();
    if (select_word && !options_.secure) {
        if (auto at = hit(context.content_position().unwrap_or(request.local)))
            if (auto word = value->text.word_at(*at))
                accept(edit_.select({ word->range.start, word->range.end }));
    } else if (!focused_ && options_.select_all_on_focus)
        accept(edit_.select_all());
    else if (!request.keyboard && (!focused_ || value->selected_text()->is_empty())) {
        if (auto at = hit(context.content_position().unwrap_or(request.local)))
            accept(edit_.select({ *at, *at }));
    }
    auto current = state::read(edit_.value());
    if (!current)
        return None();
    menu_ = rstd::rc::make_rc<TextFieldMenu::Request>(TextFieldMenu::Request { current->version(), {}, !focused_ });
    TextFieldMenu menu;
    menu.pending_ = menu_.downgrade();
    menu.position = request.keyboard ? request.window_position({ caret_.x, caret_.y + caret_.height }) : request.position;
    if (!options_.secure && !current->value().selected_text()->is_empty())
        menu.copy_text = rstd::rc::make_rc<String>(String::make(current->value().selected_text()));
    menu.paste = !options_.read_only;
    menu.select_all = !current->value().text.text()->is_empty();
    context.retain_focus_on_pointer_press();
    consume(context);
    return Some(rstd::move(menu));
}

void TextFieldState::run_command(EventContext &context, TextFieldCommand command, const TextEditState &value) {
    if (options_.read_only && (command == TextFieldCommand::Cut || command == TextFieldCommand::Paste))
        return;
    bool changed {};
    if (command == TextFieldCommand::DeleteSelection) {
        if (options_.secure || options_.read_only || value.selected_text()->is_empty())
            return;
        changed = accept(edit_.insert(""_str));
    } else if (command == TextFieldCommand::Copy || command == TextFieldCommand::Cut) {
        if (!options_.secure && !value.selected_text()->is_empty()) {
            write_request_ = None();
            write_version_ = None();
            auto version = state::read(edit_.value());
            if (version.is_err()) {
                error_ = Some(TextFieldError { .edit = Some(TextEditError { .state = Some(version.unwrap_err()) }) });
                return;
            }
            auto request = context.request_clipboard_write(value.selected_text());
            if (request.is_ok()) {
                write_request_ = Some(request.unwrap());
                write_version_ = Some(version->version());
                write_cut_ = command == TextFieldCommand::Cut;
            } else if (request.unwrap_err() == ClipboardError::Unsupported) {
                auto result = context.write_clipboard(value.selected_text());
                if (result.is_err())
                    error_ = Some(TextFieldError { .clipboard = Some(result.unwrap_err()) });
                else if (command == TextFieldCommand::Cut)
                    changed = accept(edit_.insert(""_str));
                else
                    error_ = None();
            } else
                error_ = Some(TextFieldError { .clipboard = Some(request.unwrap_err()) });
        }
    } else if (command == TextFieldCommand::Paste) {
        paste_request_ = None();
        paste_version_ = None();
        auto version = state::read(edit_.value());
        if (version.is_err()) {
            error_ = Some(TextFieldError { .edit = Some(TextEditError { .state = Some(version.unwrap_err()) }) });
            return;
        }
        const bool images = options_.accept_images && !options_.secure && !value.composing;
        auto request = context.request_clipboard(images ? ClipboardRead::ImageOrText : ClipboardRead::Text);
        if (request.is_ok()) {
            paste_request_ = Some(request.unwrap());
            paste_version_ = Some(version->version());
        } else if (request.unwrap_err() == ClipboardError::Unsupported) {
            auto result = context.read_clipboard();
            if (result.is_err())
                error_ = Some(TextFieldError { .clipboard = Some(result.unwrap_err()) });
            else
                changed = accept(edit_.insert(result->as_str()));
        } else
            error_ = Some(TextFieldError { .clipboard = Some(request.unwrap_err()) });
    } else if (command == TextFieldCommand::SelectAll)
        changed = accept(edit_.select_all());
    if (changed) {
        reset_native(context, value.composing);
        reset_blink();
        notify_edited(context, value.text);
    }
}

void TextFieldState::handle(EventContext &context, const RoutedEvent &event) {
    const auto &input = event.input;
    if (input.type == EventType::Wheel) {
        scroll_wheel(context, input.scroll_unit);
        return;
    }
    if (input.type == EventType::FocusGained || input.type == EventType::FocusLost) {
        focused_ = input.type == EventType::FocusGained;
        if (focused_) {
            original_ = Some(edit_.state().unwrap().text);
            if (menu_.get()) {
                if (menu_->opening)
                    menu_.get()->opening = false;
                else {
                    auto pending = rstd::move(menu_);
                    if (pending->command && session_->input().focus_state(id_).origin == FocusOrigin::Restored) {
                        auto current = state::read(edit_.value());
                        if (current && current->version() == pending->version)
                            run_command(context, *pending->command, current->value());
                    }
                }
            } else if (options_.select_all_on_focus)
                accept(edit_.select_all());
        } else {
            accept(edit_.cancel_composition());
            end_selection_drag();
            vertical_cursor_x_ = None();
            original_ = None();
            paste_request_ = None();
            paste_version_ = None();
            write_request_ = None();
            write_version_ = None();
        }
        reset_blink();
        context.document().invalidate_paint(event.current).unwrap();
        return;
    }
    if (input.type == EventType::TextInputCancelled) {
        accept(edit_.cancel_composition());
        return;
    }
    if (input.type == EventType::PointerCancel || input.type == EventType::CaptureLost) {
        end_selection_drag();
        return;
    }
    auto snapshot = edit_.state();
    if (snapshot.is_err()) {
        error_ = Some(TextFieldError { .edit = Some(snapshot.unwrap_err()) });
        return;
    }
    const auto &value = snapshot.unwrap();
    if (input.type == EventType::ClipboardWriteResult) {
        if (write_request_ != Some(input.clipboard_request))
            return;
        write_request_ = None();
        auto version = rstd::exchange(write_version_, None<state::Version>());
        auto current = state::read(edit_.value());
        if (current.is_err()) {
            error_ = Some(TextFieldError { .edit = Some(TextEditError { .state = Some(current.unwrap_err()) }) });
            return;
        }
        if (version.is_none() || *version != current->version())
            return;
        bool applied {};
        if (input.clipboard_error.is_some())
            error_ = Some(TextFieldError { .clipboard = input.clipboard_error });
        else if (write_cut_) {
            applied = accept(edit_.insert(""_str));
            if (applied) {
                reset_native(context, value.composing);
                reset_blink();
            }
        } else
            error_ = None();
        consume(context);
        if (applied)
            notify_edited(context, value.text);
        return;
    }
    if (input.type == EventType::ClipboardResult) {
        if (options_.read_only || paste_request_ != Some(input.clipboard_request))
            return;
        paste_request_ = None();
        auto version = rstd::exchange(paste_version_, None<state::Version>());
        auto current = state::read(edit_.value());
        if (current.is_err()) {
            error_ = Some(TextFieldError { .edit = Some(TextEditError { .state = Some(current.unwrap_err()) }) });
            return;
        }
        if (version.is_none() || *version != current->version())
            return;
        bool applied {};
        if (input.clipboard_error.is_some())
            error_ = Some(TextFieldError { .clipboard = input.clipboard_error });
        else if (input.clipboard_image.present()) {
            if (options_.accept_images && !options_.secure && !value.composing) {
                error_ = None();
                image_pasted_.emit(context, input.clipboard_image).unwrap();
            }
        } else {
            applied = accept(edit_.insert(input.text.text()));
            if (applied) {
                reset_native(context, value.composing);
                reset_blink();
            }
        }
        consume(context);
        if (applied)
            notify_edited(context, value.text);
        return;
    }
    if (options_.read_only && (input.type == EventType::TextInput || input.type == EventType::TextEditing ||
                               input.type == EventType::TextTransaction)) {
        consume(context);
        return;
    }
    if (input.type == EventType::TextInput) {
        auto result = edit_.insert(input.text.text());
        const bool changed = result.is_ok() && *result;
        (void)accept(rstd::move(result));
        native_commit_ |= changed;
        consume(context);
        if (changed)
            notify_edited(context, value.text);
        return;
    }
    if (input.type == EventType::TextEditing) {
        accept(edit_.preedit(input.text));
        consume(context);
        return;
    }
    if (input.type == EventType::TextTransaction) {
        const auto &transaction = *input.transaction.get();
        if (options_.secure && (transaction.delete_before || transaction.delete_after || transaction.editing.present())) {
            consume(context);
            return;
        }
        auto result = edit_.apply_input_transaction(transaction);
        const bool changed = result.is_ok() && *result;
        if (result.is_err())
            error_ = Some(TextFieldError { .edit = Some(result.unwrap_err()) });
        else {
            native_commit_ |= changed;
            error_ = None();
        }
        if (transaction.editing.present()) {
            auto applied = edit_.state();
            if (applied.is_ok()) {
                const auto &editing = transaction.editing;
                const auto selection = applied->display_selection.unwrap_or(applied->selection);
                const auto composing = applied->composing
                                           ? Some(TextInputSelection { applied->composition.start,
                                                                       Some(Index(applied->composition.end)) })
                                           : None<TextInputSelection>();
                if (result.is_err() || applied->display.text() != editing.text.text() ||
                    selection != TextSelection { editing.anchor, editing.cursor } || composing != editing.composition) {
                    reset_requested_ |= changed;
                    native_commit_ = false;
                    update_surrounding(*applied, true);
                }
            }
        }
        consume(context);
        if (changed)
            notify_edited(context, value.text);
        return;
    }
    PointerKey pointer { input.device, input.pointer };
    if (input.type == EventType::PointerDown &&
        (input.pointer_kind == PointerKind::Touch || input.button == PointerButton::Primary)) {
        auto position = context.content_position();
        if (position.is_none())
            return;
        const auto capture = input.pointer_kind == PointerKind::Mouse ? PointerCaptureMode::Exclusive
                                                                      : PointerCaptureMode::Routed;
        if (pointer_.is_some() || context.capture_pointer(capture).is_err())
            return;
        auto select_all = options_.select_all_on_focus && !focused_;
        pointer_ = Some(pointer);
        vertical_cursor_x_ = None();
        context.focus();
        if (auto at = hit(*position); !select_all && at.is_some() &&
                                      accept(edit_.select({ input.modifiers.shift ? value.selection.anchor : *at, *at })))
            reset_native(context, value.composing);
        reset_blink();
        consume(context);
        return;
    }
    if (input.type == EventType::PointerMove && pointer_ == Some(pointer)) {
        auto position = context.content_position();
        if (position.is_some()) {
            if (auto at = hit(*position); at.is_some())
                accept(edit_.select({ value.selection.anchor, *at }));
            if (input.pointer_kind == PointerKind::Mouse) {
                drag_position_ = Some(Point(input.position));
                if (!selection_scroll_)
                    queue_selection_scroll();
            }
        }
        consume(context);
        return;
    }
    if (input.type == EventType::PointerUp && pointer_ == Some(pointer) &&
        (input.pointer_kind == PointerKind::Touch || input.button == PointerButton::Primary)) {
        end_selection_drag();
        context.release_pointer();
        consume(context);
        return;
    }
    if (input.type != EventType::KeyDown || event.target != event.current)
        return;
    bool command = (input.modifiers.control || input.modifiers.meta) && !input.modifiers.alt;
    const bool single_line = edit_.options().single_line;
    if (value.composing && !command &&
        (input.key == Key::Left || input.key == Key::Right || input.key == Key::Home || input.key == Key::End ||
         (!single_line && (input.key == Key::Up || input.key == Key::Down)) || input.key == Key::Backspace ||
         input.key == Key::Delete || input.key == Key::Enter)) {
        consume(context);
        return;
    }
    if (options_.read_only &&
        (input.key == Key::Backspace || input.key == Key::Delete || input.key == Key::Enter ||
         (command && (input.key == Key::X || input.key == Key::V || input.key == Key::Z || input.key == Key::Y)))) {
        consume(context);
        return;
    }
    const bool line_navigation =
        !single_line && !command &&
        (input.key == Key::Up || input.key == Key::Down || input.key == Key::Home || input.key == Key::End);
    if (!line_navigation) {
        vertical_cursor_x_ = None();
        if (caret_affinity_ != TextAffinity::Downstream) {
            caret_affinity_ = TextAffinity::Downstream;
            context.document().invalidate_layout(event.current).unwrap();
        }
    }
    bool changed {};
    if (command && (input.key == Key::C || input.key == Key::X || input.key == Key::V || input.key == Key::A)) {
        const auto action = input.key == Key::C ? TextFieldCommand::Copy : input.key == Key::X ? TextFieldCommand::Cut
                                                                       : input.key == Key::V   ? TextFieldCommand::Paste
                                                                                               : TextFieldCommand::SelectAll;
        run_command(context, action, value);
        consume(context);
        return;
    }
    if (command && input.key == Key::Z)
        changed = accept(input.modifiers.shift ? edit_.redo() : edit_.undo());
    else if (command && input.key == Key::Y)
        changed = accept(edit_.redo());
    else if (input.key == Key::Left || input.key == Key::Right) {
        const bool word = command && !options_.secure;
        const auto move = input.key == Key::Left ? (word ? TextEditMove::PreviousWord : TextEditMove::Previous)
                                                 : (word ? TextEditMove::NextWord : TextEditMove::Next);
        changed = accept(edit_.move(move, input.modifiers.shift));
    } else if (line_navigation)
        changed = move_in_lines(input.key, value, input.modifiers.shift);
    else if (input.key == Key::Home || input.key == Key::End)
        changed =
            accept(edit_.move(input.key == Key::Home ? TextEditMove::Start : TextEditMove::End, input.modifiers.shift));
    else if (input.key == Key::Backspace)
        changed = accept(edit_.erase_backwards());
    else if (input.key == Key::Delete)
        changed = accept(edit_.erase_forwards());
    else if (input.key == Key::Enter) {
        if (!single_line && (!options_.submit_on_enter || input.modifiers.shift) && !value.composing)
            changed = accept(edit_.insert("\n"_str));
        else if (!value.composing && !input.repeat) {
            submitted_.emit(context, value).unwrap();
            finish_focus(options_.blur_on_submit);
        }
    } else if (input.key == Key::Escape) {
        if (!value.composing && options_.propagate_escape)
            return;
        if (value.composing)
            changed = accept(edit_.cancel_composition());
        else if (!input.repeat) {
            if (!options_.read_only && options_.restore_text_on_escape && original_.is_some())
                changed = accept(edit_.set_text(original_->text()));
            cancelled_.emit(context, edit_.state().unwrap()).unwrap();
            finish_focus(options_.blur_on_cancel);
        }
    } else if (command ||
               (input.key != Key::Unknown && input.key != Key::Space && (input.key < Key::A || input.key > Key::Z)))
        return;
    if (changed) {
        reset_native(context, value.composing);
        reset_blink();
    }
    consume(context);
    if (changed)
        notify_edited(context, value.text);
}

auto TextField::create(UiSession &session, NodeStyle style, ref<str> text, TextFieldStyle appearance,
                       TextEditOptions options, ref<str> placeholder, TextFieldOptions behavior)
    -> Result<UiId, TextFieldError> {
    if (!appearance.valid() || !behavior.valid_for(options) ||
        (options.single_line && appearance.format.wrap != TextWrap::None))
        return Err(TextFieldError { .ui = Some(UiError::InvalidValue) });
    auto model = TextEdit::create(text, options);
    if (model.is_err())
        return Err(TextFieldError { .edit = Some(model.unwrap_err()) });
    auto &ui = session.document();
    style.focusable = true;
    style.hit_self = true;
    auto created = ui.create<CustomLayout>(style);
    if (created.is_err())
        return Err(TextFieldError { .ui = Some(created.unwrap_err()) });
    auto id = created.unwrap();
    auto fail = [&](TextFieldError error) -> Result<UiId, TextFieldError> {
        ui.destroy(id);
        return Err(error);
    };
    NodeStyle child;
    child.hit_test_visible = false;
    auto label = ui.append<Text>(id, child), hint = ui.append<Text>(id, child);
    if (label.is_err() || hint.is_err())
        return fail({ .ui = Some(label.is_err() ? label.unwrap_err() : hint.unwrap_err()) });
    const UiId text_nodes[] { label.unwrap(), hint.unwrap() };
    for (auto node : text_nodes) {
        auto result = ui.set_text_format(node, appearance.format);
        if (result.is_err())
            return fail({ .ui = Some(result.unwrap_err()) });
        result = ui.set_text_effects(node, appearance.effects);
        if (result.is_err())
            return fail({ .ui = Some(result.unwrap_err()) });
    }
    ui.set_text_color(label.unwrap(), appearance.text).unwrap();
    ui.set_text_color(hint.unwrap(), appearance.placeholder).unwrap();
    ui.set_text(hint.unwrap(), placeholder).unwrap();
    auto state = ui.attach_state(id, TextFieldState(rstd::move(model).unwrap(), appearance, label.unwrap(), hint.unwrap(), behavior, placeholder));
    if (state.is_err())
        return fail({ .ui = Some(state.unwrap_err()) });
    auto layout = ui.attach_layout<TextFieldState>(id);
    if (layout.is_err())
        return fail({ .ui = Some(layout.unwrap_err()) });
    auto paint = ui.attach_paint<TextFieldState>(id);
    if (paint.is_err())
        return fail({ .ui = Some(paint.unwrap_err()) });
    auto attached_behavior = session.input().attach_behavior<TextFieldState>(id);
    if (attached_behavior.is_err())
        return fail({ .input = Some(attached_behavior.unwrap_err()) });
    auto bound = ui.state<TextFieldState>(id)->bind(session, id);
    if (bound.is_err())
        return fail(bound.unwrap_err());
    return Ok(id);
}
} // namespace vui
