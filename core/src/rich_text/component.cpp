module;
#include <rstd/macro.hpp>

module vui.rich_text;
import :component;
import vui;
import veccss;
import :math;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::collections::HashMap;
using rstd::collections::HashSet;
using rstd::rc::Rc;
using rstd::sync::Arc;
using rstd::sync::atomic::Atomic;
using rstd::sync::atomic::Ordering;

namespace vui {
namespace {
Atomic<Serial> next_document_revision { 1 };

auto rich_text_error(veccss::Error error) -> RichTextError {
    return error == veccss::Error::Limit ? RichTextError::Limit : RichTextError::InvalidInput;
}
}

struct RichTextDocument::Data {
    veccss::Document tree;
    Vec<veccss::ComputedStyle> styles;
    Serial revision;
    HashMap<veccss::NodeId, rich_text_detail::Formula> formulas;
    struct InlineSpan {
        veccss::NodeId id, text_node;
        ref<str> name, alternate;
    };
    Vec<InlineSpan> inline_spans;
    MemoryVector<ref<str>> image_sources { memory_allocator(MemoryKind::Text) };

    void read_inline_span(veccss::NodeId id, const veccss::Node &node) {
        const auto name = node.attribute("data-vui-inline"_str);
        if (!name || (*name)->is_empty() || node.children.len() != usize(1))
            return;
        const auto &child = tree.node(node.children[usize()]);
        const auto &style = styles[usize(id)];
        if (!child.is_text() || child.text.is_empty() || style.display != veccss::Display::Inline ||
            style.visibility != veccss::Visibility::Visible)
            return;
        for (auto parent = node.parent; parent != veccss::no_node; parent = tree.node(parent).parent)
            if (styles[usize(parent)].display == veccss::Display::None)
                return;
        inline_spans.push({ id, node.children[usize()], *name, child.text.as_str() });
    }

    Data(veccss::Document tree, Vec<veccss::ComputedStyle> styles, Serial revision)
        : tree(rstd::move(tree)), styles(rstd::move(styles)), revision(revision) {
        auto seen = HashSet<ref<str>>::make();
        veccss::NodeId next {};
        for (const auto &node : this->tree.nodes()) {
            auto id = next++;
            if (node.name.as_str() == "span"_str)
                read_inline_span(id, node);
            if (node.name.as_str() == "math"_str) {
                auto formula = rich_text_detail::MathReader { this->tree }.parse(id);
                if (formula.expression || !formula.source.is_empty())
                    formulas.insert(veccss::NodeId(id), rstd::move(formula));
            }
            if (node.role != veccss::ContentRole::Image || node.resource.is_empty())
                continue;
            if (seen.insert(node.resource.as_str()))
                image_sources.push(node.resource.as_str());
        }
    }
};

RichTextDocument::RichTextDocument(Arc<Data> data) : data_(rstd::move(data)) {}
RichTextDocument::RichTextDocument(const RichTextDocument &other) : data_(other.data_.clone()) {}
RichTextDocument::RichTextDocument(RichTextDocument &&) noexcept = default;
auto RichTextDocument::operator=(RichTextDocument other) noexcept -> RichTextDocument & {
    data_ = rstd::move(other.data_);
    return *this;
}
RichTextDocument::~RichTextDocument() = default;

auto RichTextDocument::image_sources() const -> slice<ref<str>> { return data_->image_sources.as_slice(); }

auto RichTextDocument::from_html(ref<str> source, const veccss::CssPolicy &policy) -> Result<RichTextDocument, RichTextError> {
    auto html = veccss::html::parse(source, {}, policy);
    if (html.is_err())
        return Err(rich_text_error(html.unwrap_err()));
    auto parsed = html.unwrap();
    auto styles = veccss::compute_styles(parsed.tree, parsed.sheets.as_slice());
    if (styles.is_err())
        return Err(rich_text_error(styles.unwrap_err()));
    const auto revision = next_document_revision.fetch_add(Serial(1), Ordering::Relaxed);
    if (revision == ~Serial {})
        rstd::panic("rich text document revision exhausted");
    return Ok(RichTextDocument(Arc<Data>::make_in(memory_allocator(MemoryKind::Text),
                                                  rstd::move(parsed.tree),
                                                  styles.unwrap(),
                                                  revision)));
}
}

namespace vui::rich_text_detail {
auto canvas_color(veccss::Color color) -> Color {
    return Color::from_srgba8(color.red, color.green, color.blue, color.alpha).unwrap();
}

auto translucent(Color color) -> bool {
    return color.a > 0 && color.a < 1;
}

void paint_color(Canvas &canvas, bool composite, auto paint) {
    if (composite)
        canvas.save_layer({ .blend_space = LayerColorSpace::Srgb });
    paint();
    if (composite)
        canvas.restore();
}

auto css_rect(vectext::Rect rect) -> veccss::Rect { return { rect.x, rect.y, rect.width, rect.height }; }
auto canvas_rect(veccss::Rect rect) -> Rect { return { rect.x, rect.y, rect.width, rect.height }; }
auto canvas_shape(veccss::RoundedClip clip) -> Option<Shape> {
    if (!clip.radius.circular())
        return None();
    const auto &[tl, tr, br, bl] = clip.radius;
    auto shape = Shape::rounded_rect(canvas_rect(clip.bounds), CornerRadii { tl.x, tr.x, br.x, bl.x });
    return shape.radii == shape.normalized().radii ? Some(shape) : None<Shape>();
}

void append_outline(Vec<PathCommand> &commands, veccss::RoundedClip clip) {
    const auto [x, y, width, height] = clip.bounds;
    const auto right = x + width, bottom = y + height;
    const auto &[tl, tr, br, bl] = clip.radius;
    constexpr auto k = 1 - 0.5522847498307936;
    commands.push({ PathVerb::Move, { x + tl.x, y } });
    commands.push({ PathVerb::Line, { right - tr.x, y } });
    commands.push({ PathVerb::Cubic, { right, y + tr.y }, { right - tr.x * k, y }, { right, y + tr.y * k } });
    commands.push({ PathVerb::Line, { right, bottom - br.y } });
    commands.push({ PathVerb::Cubic, { right - br.x, bottom }, { right, bottom - br.y * k }, { right - br.x * k, bottom } });
    commands.push({ PathVerb::Line, { x + bl.x, bottom } });
    commands.push({ PathVerb::Cubic, { x, bottom - bl.y }, { x + bl.x * k, bottom }, { x, bottom - bl.y * k } });
    commands.push({ PathVerb::Line, { x, y + tl.y } });
    commands.push({ PathVerb::Cubic, { x + tl.x, y }, { x, y + tl.y * k }, { x + tl.x * k, y } });
    commands.push({ PathVerb::Close });
}

auto box_path(veccss::RoundedClip outer, Option<veccss::RoundedClip> hole = {}) -> Result<Path, PathError> {
    auto commands = Vec<PathCommand>::with_capacity(usize(hole ? 20 : 10));
    append_outline(commands, outer);
    if (hole && hole->bounds.width > 0 && hole->bounds.height > 0)
        append_outline(commands, *hole);
    return Path::create(commands.as_slice());
}

void clip_box(Canvas &canvas, veccss::RoundedClip box) {
    if (auto shape = canvas_shape(box))
        canvas.clip(*shape);
    else if (auto path = box_path(box))
        canvas.clip_path(path.unwrap());
}

void fill_box(Canvas &canvas, veccss::RoundedClip box, Color color) {
    if (auto shape = canvas_shape(box))
        canvas.fill(*shape, color);
    else if (auto path = box_path(box))
        canvas.fill_path(path.unwrap(), color);
}

auto border_path(const veccss::SolidBorder &border) -> Result<Path, PathError> {
    auto commands = Vec<PathCommand>::with_capacity(usize(border.segment ? 5 : 20));
    const auto append = [&](Point a, Point b, Point c, Point d) {
        commands.push({ PathVerb::Move, a });
        commands.push({ PathVerb::Line, b });
        commands.push({ PathVerb::Line, c });
        if (c != d)
            commands.push({ PathVerb::Line, d });
        commands.push({ PathVerb::Close });
    };
    if (const auto &edge = border.segment) {
        const auto point = [](veccss::Point p) {
            return Point { p.x, p.y };
        };
        append(point(edge->outer_start), point(edge->outer_end), point(edge->inner_end), point(edge->inner_start));
    } else {
        const auto [x, y, w, h] = border.bounds;
        const auto d = rstd::cmp::min(w, h) / 2;
        const Point outer[] { { x, y }, { x + w, y }, { x + w, y + h }, { x, y + h } };
        const Point inner[] { { x + d, y + d }, { x + w - d, y + d }, { x + w - d, y + h - d }, { x + d, y + h - d } };
        for (unsigned i {}; i < 4; ++i) {
            if (!(border.sides & (1u << i)))
                continue;
            const auto j = (i + 1) % 4;
            append(outer[i], outer[j], inner[j], inner[i]);
        }
    }
    return Path::create(commands.as_slice());
}

void paint_border(Canvas &canvas, const veccss::SolidBorder &border) {
    if (border.bounds.width <= 0 || border.bounds.height <= 0)
        return;
    canvas.save();
    if (border.clip)
        canvas.clip(Shape::rectangle(canvas_rect(*border.clip)));
    const auto color = canvas_color(border.color);
    if (border.segment || border.sides != 15) {
        auto path = border_path(border);
        if (!path) {
            canvas.restore();
            return;
        }
        if (border.segment)
            canvas.fill_path(rstd::move(path).unwrap(), color);
        else
            canvas.clip_path(rstd::move(path).unwrap());
    }
    if (!border.segment) {
        const veccss::RoundedClip box { border.bounds, border.radius };
        if (auto shape = canvas_shape(box))
            canvas.border(*shape, border.width, color);
        else {
            const auto [x, y, width, height] = border.bounds;
            const auto d = border.width;
            const veccss::Rect inner { x + d, y + d, width - 2 * d, height - 2 * d };
            if (auto path = box_path(box, Some(veccss::RoundedClip { inner, border.radius.inner(border.bounds, inner) })))
                canvas.fill_path(path.unwrap(), color, PathFillRule::EvenOdd);
        }
    }
    canvas.restore();
}

auto shadow_cutout(Rect area, veccss::RoundedClip hole) -> Result<Path, PathError> {
    const auto [x, y, width, height] = hole.bounds;
    const auto right = x + width, bottom = y + height;
    const auto left = rstd::cmp::min(x, area.x), top = rstd::cmp::min(y, area.y);
    const auto end = rstd::cmp::max(right, area.x + area.width), base = rstd::cmp::max(bottom, area.y + area.height);
    return box_path({ { left, top, end - left, base - top }, {} }, Some(veccss::RoundedClip(hole)));
}

auto css_filter(const veccss::PaintedFilters &filters) -> Option<LayerFilter> {
    Vec<FilterStep> steps;
    const auto append = [&](FilterStep op) {
        steps.push(rstd::move(op));
        return Index(steps.len().to_primitive() + 1);
    };
    Index current {};
    for (const auto &op : filters.operations) {
        const auto original = current;
        if (op.sigma > 0)
            current = append({ .kind = FilterKind::Blur, .input = current, .x = op.sigma, .y = op.sigma, .srgb = true });
        if (op.kind == veccss::FilterOperation::Kind::Brightness && op.amount != 1) {
            FilterStep brightness { .kind = FilterKind::ColorMatrix, .input = current, .srgb = true };
            brightness.matrix[0] = brightness.matrix[6] = brightness.matrix[12] = float(op.amount);
            brightness.matrix[18] = 1;
            current = append(rstd::move(brightness));
        } else if (op.kind == veccss::FilterOperation::Kind::DropShadow) {
            const auto shifted = append({ .kind = FilterKind::Offset, .input = current, .x = op.offset.x, .y = op.offset.y });
            const auto color = op.shadow_color(filters.current);
            FilterStep tint { .kind = FilterKind::ColorMatrix, .input = shifted, .srgb = true };
            tint.matrix[4] = color.red / 255.f;
            tint.matrix[9] = color.green / 255.f;
            tint.matrix[14] = color.blue / 255.f;
            tint.matrix[18] = color.alpha / 255.f;
            const auto shadow = append(rstd::move(tint));
            current = append({ .kind = FilterKind::Composite, .input = original, .input2 = shadow, .srgb = true });
        }
    }
    if (steps.is_empty())
        return None();
    auto filter = LayerFilter::create(steps.as_slice());
    return filter ? Some(filter.unwrap()) : None<LayerFilter>();
}

auto blur_filter(Scalar sigma) -> Option<LayerFilter> {
    if (sigma <= 0)
        return None();
    const FilterStep blur[] { { .kind = FilterKind::Blur, .x = sigma, .y = sigma } };
    auto filter = LayerFilter::create(slice<FilterStep>::from_array(blur));
    return filter ? Some(filter.unwrap()) : None<LayerFilter>();
}

void paint_shadow(Canvas &canvas, const veccss::PaintedShadow &shadow) {
    const auto bounds = canvas_rect(shadow.box.bounds);
    const auto box = canvas_shape(shadow.box);
    const auto caster = canvas_shape(shadow.caster);
    const auto color = canvas_color(shadow.color);
    canvas.save();
    if (shadow.clip)
        canvas.clip(Shape::rectangle(canvas_rect(*shadow.clip)));
    const bool composite = color.a < 1 || shadow.sigma > 0;
    if (composite)
        canvas.save_layer({ .region = Some(canvas_rect(shadow.ink)), .blend_space = LayerColorSpace::Srgb });
    const auto thickness = (bounds.width - shadow.caster.bounds.width) / 2;
    if (shadow.inset && (shadow.caster.bounds.width <= 0 || shadow.caster.bounds.height <= 0))
        fill_box(canvas, shadow.box, color);
    else if (shadow.inset && shadow.sigma == 0 && thickness >= 0 && box && caster && box->inset(thickness) == caster->normalized())
        canvas.border(*box, thickness, color);
    else if (shadow.inset) {
        clip_box(canvas, shadow.box);
        const auto edge = shadow.sigma * 3;
        const Rect area { bounds.x - edge, bounds.y - edge, bounds.width + edge * 2, bounds.height + edge * 2 };
        if (auto path = shadow_cutout(area, shadow.caster)) {
            if (shadow.sigma > 0)
                canvas.save_layer({ .filter = blur_filter(shadow.sigma), .region = Some(Rect(area)) });
            canvas.fill_path(path.unwrap(), color, PathFillRule::EvenOdd);
            if (shadow.sigma > 0)
                canvas.restore();
        }
    } else if (auto clip = shadow_cutout(canvas_rect(shadow.ink), shadow.box)) {
        // Clip the blurred result, so the occluded interior still contributes at rounded corners.
        canvas.clip_path(clip.unwrap(), PathFillRule::EvenOdd);
        if (shadow.sigma > 0)
            canvas.save_layer({ .filter = blur_filter(shadow.sigma), .region = Some(canvas_rect(shadow.ink)) });
        fill_box(canvas, shadow.caster, color);
        if (shadow.sigma > 0)
            canvas.restore();
    }
    if (composite)
        canvas.restore();
    canvas.restore();
}

auto text_whitespace(veccss::WhiteSpace mode) -> vectext::TextWhitespace {
    using Space = vectext::TextWhitespace;
    switch (mode) {
    case veccss::WhiteSpace::Pre:
        return Space::PreserveNoWrap;
    case veccss::WhiteSpace::NoWrap:
        return Space::TrimNoWrap;
    case veccss::WhiteSpace::PreWrap:
        return Space::PreserveWrap;
    case veccss::WhiteSpace::BreakSpaces:
        return Space::BreakSpaces;
    default:
        return Space::TrimWrap;
    }
}

auto text_alignment(const veccss::TextRequest &request, bool overflow) -> TextAlignment {
    const auto align = veccss::line_alignment(request.alignment, request.direction, overflow);
    if (align == veccss::LineAlignment::Center)
        return TextAlignment::Center;
    return align == veccss::LineAlignment::Right ? TextAlignment::Right : TextAlignment::Left;
}

struct GlyphShadow {
    Point offset;
    Scalar sigma;
    Color color;
    TextColors spans;
};

auto glyph_shadows(const veccss::TextRequest &request, veccss::ParagraphLayout &result) -> MemoryVector<GlyphShadow> {
    MemoryVector<GlyphShadow> shadows { memory_allocator(MemoryKind::Text) };
    if (request.intrinsic)
        return shadows;
    const auto end = Index(request.text->len().to_primitive());
    Scalar left {}, top {}, right {}, bottom {};
    const auto append = [&](TextRange range, const veccss::TextStyle &style) {
        for (auto i = style.shadows.len(); i != usize();) {
            const auto &value = style.shadows[--i];
            const auto color = canvas_color(value.color ? *value.color : style.color);
            if (color.a == 0)
                continue;
            const Point offset { value.offset.x, value.offset.y };
            const auto sigma = value.blur / 2;
            GlyphShadow shadow { offset, sigma, color };
            if (range.start || range.end != end) {
                const TextColorSpan span[] { { range, color } };
                auto colors = TextColors::create(request.text, slice<TextColorSpan>::from_array(span));
                if (!colors)
                    continue;
                shadow.spans = colors.unwrap();
            }
            shadows.push(rstd::move(shadow));
            left = rstd::cmp::min(left, offset.x - 3 * sigma);
            top = rstd::cmp::min(top, offset.y - 3 * sigma);
            right = rstd::cmp::max(right, offset.x + 3 * sigma);
            bottom = rstd::cmp::max(bottom, offset.y + 3 * sigma);
        }
    };
    if (request.spans.is_empty())
        append({ 0, end }, request.style);
    for (usize i {}; i < request.spans.len();) {
        const auto &span = request.spans[i++];
        if (span.style.shadows.is_empty())
            continue;
        TextRange range { span.range.begin, span.range.end };
        while (i < request.spans.len() && request.spans[i].range.begin == range.end && request.spans[i].style.color == span.style.color &&
               request.spans[i].style.shadows == span.style.shadows)
            range.end = request.spans[i++].range.end;
        append(range, span.style);
    }
    if (!shadows.is_empty())
        result.ink = Some(veccss::Rect { left, top, result.size.width + right - left, result.size.height + bottom - top });
    return shadows;
}

auto for_text_boxes(const TextLayout &layout, veccss::TextRange range, bool use_font_metrics, auto visit, Option<TextRange> paint = {}) -> bool {
    const auto append = [&](const auto &box) {
        auto rect = css_rect(box.bounds);
        Scalar hanging_right {};
        if (use_font_metrics && usize(box.line) < layout.lines().len()) {
            const auto &line = layout.lines()[usize(box.line)];
            hanging_right = line.hanging_right(box.bounds);
            if (line.font_ascent + line.font_descent > 0) {
                rect.y = line.baseline - line.font_ascent;
                rect.height = line.font_ascent + line.font_descent;
            }
        }
        visit(rect, hanging_right);
    };
    auto boxes = layout.range_boxes({ range.begin, range.end }, paint);
    if (!boxes)
        return false;
    for (const auto &box : *boxes)
        append(box);
    if (use_font_metrics && boxes->is_empty()) {
        if (auto index = layout.boundaries().snap(range.begin, TextBoundaryBias::After))
            if (auto caret = layout.caret(*index))
                append(*caret);
    }
    return true;
}

auto text_range_boxes(const TextLayout &layout, veccss::TextRange range, bool use_font_metrics, Option<TextRange> paint = {}) -> Vec<veccss::Rect> {
    Vec<veccss::Rect> result;
    if (range.begin > range.end)
        return result;
    const auto start = layout.boundaries().snap(range.begin, TextBoundaryBias::Before);
    const auto end = layout.boundaries().snap(range.end, TextBoundaryBias::After);
    if (start && end)
        for_text_boxes(layout, { *start, *end }, use_font_metrics, [&](veccss::Rect rect, Scalar) {
            result.push(rstd::move(rect));
        },
                       paint);
    return result;
}

auto text_caret_box(const TextLayout &layout, veccss::Index at) -> Option<veccss::Rect> {
    if (auto index = layout.boundaries().snap(at, TextBoundaryBias::After))
        if (auto caret = layout.caret(*index))
            return Some(css_rect(caret->bounds));
    return None();
}

auto vertical_boxes(const vectext::VerticalLayout &layout, veccss::TextRange range, Option<veccss::TextRange> paint = {}) -> Vec<veccss::Rect> {
    Vec<veccss::Rect> boxes;
    for (const auto &cluster : layout.clusters) {
        if (cluster.range.start >= range.end || cluster.range.end <= range.begin ||
            (paint && (cluster.range.start < paint->begin || cluster.range.start >= paint->end)))
            continue;
        auto rect = css_rect(cluster.bounds);
        if (!boxes.is_empty()) {
            auto &last = boxes[boxes.len() - usize(1)];
            if (last.x == rect.x && last.width == rect.width && last.y + last.height == rect.y) {
                last.height += rect.height;
                continue;
            }
        }
        boxes.push(rstd::move(rect));
    }
    return boxes;
}

auto vertical_hit(const vectext::VerticalLayout &layout, veccss::Point point) -> Option<veccss::ParagraphHit> {
    Option<veccss::ParagraphHit> nearest;
    veccss::Scalar best {};
    for (const auto &cluster : layout.clusters) {
        const auto &box = cluster.bounds;
        const auto dx = rstd::cmp::max(veccss::Scalar {}, rstd::cmp::max(box.x - point.x, point.x - box.x - box.width));
        const auto dy = rstd::cmp::max(veccss::Scalar {}, rstd::cmp::max(box.y - point.y, point.y - box.y - box.height));
        const auto distance = dx * dx + dy * dy;
        if (!nearest || distance < best) {
            best = distance;
            nearest = Some(veccss::ParagraphHit { point.y < box.y + box.height / 2 ? cluster.range.start : cluster.range.end, distance == 0 });
            if (!distance)
                break;
        }
    }
    return nearest;
}

auto vertical_caret(const vectext::VerticalLayout &layout, veccss::Index at) -> Option<veccss::Rect> {
    Option<veccss::Rect> caret;
    for (const auto &cluster : layout.clusters) {
        const auto &box = cluster.bounds;
        if (at <= cluster.range.start)
            return Some(veccss::Rect { box.x, box.y, box.width, 1 });
        caret = Some(veccss::Rect { box.x, box.y + box.height, box.width, 1 });
        if (at < cluster.range.end)
            break;
    }
    return caret;
}

struct Paragraph {
    TextLayout layout;
    Color base;
    TextColors colors;
    TextDecorations decorations;
    TextInlineImages inline_images;
    MemoryVector<GlyphShadow> shadows;
    Option<TextLayout> full;
    Option<vectext::VerticalLayout> vertical;

    auto logical() const -> const TextLayout & {
        return full ? *full : layout;
    }
    auto hit_test(veccss::Point point) const -> Option<veccss::ParagraphHit> {
        if (vertical)
            return vertical_hit(*vertical, point);
        if (auto hit = logical().hit_grapheme({ point.x, point.y }))
            return Some(veccss::ParagraphHit { hit->byte_index, hit->inside });
        return None();
    }
    auto word(veccss::Index at) const -> Option<veccss::TextRange> {
        if (auto span = logical().boundaries().word_at(at))
            return Some(veccss::TextRange { span->range.start, span->range.end });
        return None();
    }
    auto range_boxes(veccss::TextRange range) const -> Vec<veccss::Rect> {
        return vertical ? vertical_boxes(*vertical, range) : text_range_boxes(logical(), range, true);
    }
    auto caret_box(veccss::Index at) const -> Option<veccss::Rect> {
        return vertical ? vertical_caret(*vertical, at) : text_caret_box(logical(), at);
    }
    auto highlight_boxes(veccss::HighlightQuery query) const -> Vec<veccss::Rect> {
        const auto range = query.selection;
        if (range.begin == range.end)
            return {};
        if (vertical)
            return vertical_boxes(*vertical, range, query.paint);
        if (auto hidden = layout.hidden_range(); hidden && range.begin >= hidden->start)
            return {};
        Option<TextRange> paint;
        if (query.paint)
            paint = Some(TextRange { query.paint->begin, query.paint->end });
        return text_range_boxes(layout, range, false, paint);
    }
    auto paragraph_range(veccss::Index at) const -> Option<veccss::TextRange> {
        if (auto span = hard_line_range(logical(), at))
            return Some(veccss::TextRange { span->start, span->end });
        return None();
    }
};

struct TextAdapter {
    UiDocument &document;

    auto layout(const veccss::TextRequest &request) const -> Result<veccss::ParagraphLayout, veccss::Error> {
        auto allocator = memory_allocator(MemoryKind::Text);
        MemoryVector<vectext::TextFontSpan> fonts { allocator.clone() };
        MemoryVector<TextColorSpan> colors { allocator.clone() };
        MemoryVector<TextDecorationSpan> decorations { allocator.clone() };
        const auto family = [](const veccss::TextStyle &style) {
            return style.font_family->is_empty() ? "sans"_str : style.font_family;
        };
        const auto base_family = family(request.style);
        const auto autospace = [&](const veccss::TextStyle &style) -> vectext::TextAutospace {
            using Mode = veccss::TextAutospace::Mode;
            if (style.autospace.mode == Mode::None ||
                (request.writing_mode != veccss::WritingMode::HorizontalTb && request.text_orientation == veccss::TextOrientation::Upright))
                return {};
            const bool normal = style.autospace.mode != Mode::Explicit;
            return { normal || style.autospace.alpha, normal || style.autospace.numeric, style.autospace_size };
        };
        const auto base_spacing = autospace(request.style);
        bool needs_strut = !request.images.is_empty();
        MemoryVector<MemoryVector<vectext::FontFeature>> features { allocator.clone() };
        MemoryVector<MemoryVector<vectext::FontVariation>> variations { allocator.clone() };
        const auto settings = [&]<class T>(MemoryVector<MemoryVector<T>> &storage, auto input) -> slice<T> {
            if (input.is_empty())
                return {};
            MemoryVector<T> list { allocator.clone() };
            list.reserve(input.len());
            for (const auto &f : input)
                list.push({ f.tag, f.value });
            storage.push(rstd::move(list));
            return storage[storage.len() - usize(1)].as_slice();
        };
        const auto spacing_trim = [](veccss::TextSpacingTrim mode) {
            using Trim = vectext::TextSpacingTrim;
            switch (mode) {
            case veccss::TextSpacingTrim::SpaceAll:
                return Trim::SpaceAll;
            case veccss::TextSpacingTrim::TrimBoth:
                return Trim::TrimBoth;
            case veccss::TextSpacingTrim::TrimAll:
                return Trim::TrimAll;
            case veccss::TextSpacingTrim::TrimStart:
                return Trim::TrimStart;
            case veccss::TextSpacingTrim::SpaceFirst:
                return Trim::SpaceFirst;
            default:
                return Trim::Normal;
            }
        };
        const auto slant = [](veccss::SlantMatch match) {
            return match == veccss::SlantMatch::ObliqueFirst ? vectext::SlantMatch::ObliqueFirst : match == veccss::SlantMatch::ItalicOnly ? vectext::SlantMatch::ItalicOnly
                                                                                                                                           : vectext::SlantMatch::ItalicFirst;
        };
        if (request.spans.is_empty() && !request.style.font_features.is_empty() && !request.text->is_empty())
            fonts.push({ .range = { 0, Index(request.text->len().to_primitive()) }, .features = settings(features, request.style.font_features) });
        const auto whitespace = request.editable && request.white_space != veccss::WhiteSpace::BreakSpaces
                                    ? vectext::TextWhitespace::Preserve
                                    : text_whitespace(request.white_space);
        bool unwrapped = !veccss::wraps_lines(request.white_space);
        for (const auto &span : request.spans) {
            const TextRange range { span.range.begin, span.range.end };
            const auto &style = span.style;
            const auto color = canvas_color(style.color);
            const auto face = family(style);
            const bool different_family = face != base_family || style.font_fallbacks != request.style.font_fallbacks;
            const bool different_axes = style.font_variations != request.style.font_variations;
            const bool different_language = !style.language->is_empty() && style.language != request.language;
            const auto spacing = autospace(style);
            const bool separate_metrics = style.baseline_shift || style.font_size != request.style.font_size;
            needs_strut |= separate_metrics;
            const auto min_height = style.line_height > request.line_height ? style.line_height : 0.;
            const auto spaces = request.editable ? whitespace : text_whitespace(style.white_space);
            if (!request.editable && (span.soft_break_after || veccss::wraps_lines(style.white_space) || (span.wrap_before && *span.wrap_before)))
                unwrapped = false;
            if (style.baseline_shift || different_language || spacing != base_spacing || spaces != whitespace || span.wrap_before || span.soft_break_after || different_family || different_axes || style.font_weight != request.style.font_weight || style.italic != request.style.italic ||
                style.font_size != request.style.font_size || style.letter_spacing != request.style.letter_spacing || style.spacing_trim != request.style.spacing_trim || style.hyphens != request.style.hyphens ||
                style.slant_match != request.style.slant_match || style.allow_synthetic_weight != request.style.allow_synthetic_weight || !style.font_features.is_empty() || min_height > 0) {
                fonts.push({ .range = range,
                             .italic = Some(bool(style.italic)),
                             .size = Some(Scalar(style.font_size)),
                             .weight = Some(unsigned(style.font_weight)),
                             .family = different_family ? Some(ref<str>(face)) : None<ref<str>>(),
                             .fallback_families = different_family ? style.font_fallbacks : slice<String> {},
                             .min_line_height = min_height,
                             .character_spacing = Some(Scalar(style.letter_spacing)),
                             .features = settings(features, style.font_features),
                             .variations = different_axes ? Some(settings(variations, style.font_variations)) : None<slice<vectext::FontVariation>>(),
                             .spacing_trim = Some(spacing_trim(style.spacing_trim)),
                             .soft_hyphens = Some(style.hyphens != veccss::Hyphens::None),
                             .whitespace = Some(vectext::TextWhitespace(spaces)),
                             .wrap_before = span.wrap_before,
                             .soft_break_after = span.soft_break_after,
                             .allow_synthetic_weight = Some(bool(style.allow_synthetic_weight)),
                             .slant_match = Some(slant(style.slant_match)),
                             .language = different_language ? Some(ref<str>(style.language)) : None<ref<str>>(),
                             .autospace = Some(vectext::TextAutospace(spacing)),
                             .baseline_shift = style.baseline_shift,
                             .shifted_line_height = separate_metrics ? style.line_height : 0 });
            }
            if (style.color != request.style.color)
                colors.push({ range, color });
            if (style.underline || style.strike) {
                constexpr Color clear { 0, 0, 0, 0 };
                const auto line = style.decoration_color ? canvas_color(*style.decoration_color) : color;
                decorations.push({ .range = range, .underline = style.underline ? line : clear, .strikethrough = style.strike ? line : clear });
            }
        }
        MemoryVector<vectext::TextInlineObject> objects { allocator.clone() };
        MemoryVector<veccss::Index> image_indices { allocator.clone() };
        usize image_index {}, space_index {};
        while (image_index < request.images.len() || space_index < request.spaces.len()) {
            if (space_index < request.spaces.len() &&
                (image_index == request.images.len() || request.spaces[space_index].range.begin < request.images[image_index].range.begin)) {
                const auto &space = request.spaces[space_index++];
                const auto edge = space.edge == veccss::InlineEdge::Start ? vectext::TextInlineEdge::Start : vectext::TextInlineEdge::End;
                objects.push({ .range = { space.range.begin, space.range.end }, .advance = space.advance, .edge = edge });
                image_indices.push(veccss::Index(veccss::no_node));
                continue;
            }
            image_indices.push(static_cast<veccss::Index>(image_index.to_primitive()));
            const auto &image = request.images[image_index++];
            using Alignment = vectext::TextInlineAlignment;
            const auto alignment = image.vertical_align == veccss::VerticalAlign::Top      ? Alignment::LineTop
                                   : image.vertical_align == veccss::VerticalAlign::Bottom ? Alignment::LineBottom
                                                                                           : Alignment::Baseline;
            const auto box = image.metrics();
            objects.push({ .range = { image.range.begin, image.range.end }, .advance = image.size.width, .ascent = box.above, .descent = box.below, .ink = { 0, box.offset, image.size.width, image.size.height }, .alignment = alignment });
        }
        auto font_spans = vectext::TextFontSpans::create(request.text, fonts.as_slice());
        auto text_colors = TextColors::create(request.text, colors.as_slice());
        auto text_decorations = TextDecorations::create(request.text, decorations.as_slice());
        auto inline_objects = vectext::TextInlineObjects::create(request.text, objects.as_slice());
        if (!font_spans || !text_colors || !text_decorations || !inline_objects)
            return Err(veccss::Error::Backend);
        const bool vertical = request.writing_mode != veccss::WritingMode::HorizontalTb && request.images.is_empty() && request.spaces.is_empty();
        const bool minimum = !vertical && request.intrinsic && request.intrinsic_width == veccss::IntrinsicWidth::MinContent && !unwrapped;
        auto width = request.intrinsic || vertical ? None<Scalar>() : Some(Scalar(request.width));
        if (minimum)
            width = Some(Scalar(0));
        MemoryVector<vectext::TextLineBand> line_bands { allocator.clone() };
        for (const auto &band : request.line_bands)
            line_bands.push({ band.bottom, band.left, band.right });
        const auto direction = request.direction == veccss::Direction::Rtl   ? TextDirection::RightToLeft
                               : request.direction == veccss::Direction::Ltr ? TextDirection::LeftToRight
                                                                             : TextDirection::Auto;
        TextRequest shape {
            .text = request.text,
            .family = base_family,
            .language = request.language,
            .size = request.style.font_size,
            .width = width,
            .direction = document.supports_text_direction(direction) ? direction : TextDirection::Auto,
            .wrap = unwrapped ? TextWrap::None : request.emergency_wrap() ? TextWrap::WordOrCharacter
                                                                          : TextWrap::Word,
            .italic = request.style.italic,
            .alignment = text_alignment(request, false),
            .whitespace = whitespace,
            .inline_objects = inline_objects.unwrap(),
            .font_spans = font_spans.unwrap(),
            .character_spacing = request.style.letter_spacing,
            .spacing = { .policy = vectext::TextSpacingPolicy::Web },
            .line_metrics = request.primary_font_metrics ? vectext::TextLineMetrics::RoundedPrimaryFont : vectext::TextLineMetrics::RoundedFonts,
            .line_advance = request.line_height <= 0 ? vectext::TextLineAdvance::LineBox
                            : needs_strut            ? vectext::TextLineAdvance::Strut
                                                     : vectext::TextLineAdvance::ExactHeight,
            .variations = settings(variations, request.style.font_variations),
            .variation_mode = vectext::FontVariationMode::MatchAxes,
            .line_height = request.line_height > 0 ? Some(Scalar(request.line_height)) : None<Scalar>(),
            .weight = Some(unsigned(request.style.font_weight)),
            .fallback_families = request.style.font_fallbacks,
            .overflow_alignment = Some(text_alignment(request, true)),
            .line_bands = line_bands.as_slice(),
            .first_line_indent = minimum ? 0. : request.text_indent,
            .indent_right = request.direction == veccss::Direction::Rtl,
            .trailing_empty_line = request.trailing_empty_line || request.editable,
            .spacing_trim = spacing_trim(request.style.spacing_trim),
            .autospace = base_spacing,
            .soft_hyphens = request.style.hyphens != veccss::Hyphens::None,
            .allow_synthetic_weight = request.style.allow_synthetic_weight,
            .slant_match = slant(request.style.slant_match),
        };
        if (request.max_lines) {
            shape.max_lines = request.max_lines;
            shape.overflow = vectext::TextOverflow::Ellipsis;
        }
        const bool ellipsis = !vertical && request.text_overflow == veccss::TextOverflow::Ellipsis;
        vectext::ShapedParagraph local;
        auto *paragraph = &local;
        if (request.preparation && request.preparation->data) {
            if (auto previous = rstd::any::downcast_mut<vectext::ShapedParagraph>(request.preparation->data->deref_mut()))
                paragraph = &**previous;
        }
        if (request.preparation || ellipsis)
            shape.paragraph = paragraph;
        auto laid_out = document.shape_text(ellipsis ? TextRequest(shape) : rstd::move(shape));
        if (!laid_out)
            return Err(veccss::Error::Backend);
        auto layout = laid_out.unwrap();
        auto layout_objects = layout.inline_objects();
        MemoryVector<Option<TextInlineImage>> image_frames { allocator.clone() };
        for (usize i {}; i < layout_objects.objects().len(); ++i)
            image_frames.push(Option<TextInlineImage> {});
        auto pending_images = TextInlineImages::create_pending(rstd::move(layout_objects), image_frames.as_slice());
        if (!pending_images)
            return Err(veccss::Error::Backend);
        const auto bounds = layout.logical_bounds();
        veccss::ParagraphLayout result { .size = { bounds.width, bounds.height } };
        if (request.intrinsic && request.text_indent && !vertical) {
            // A line's advance excludes the offset of its first glyph.
            result.size.width = 0;
            auto indent = request.text_indent;
            for (const auto &line : layout.lines()) {
                result.size.width = rstd::cmp::max(result.size.width, line.logical.width + indent);
                indent = 0;
            }
        }
        if (request.intrinsic)
            result.ink = Some(css_rect(layout.ink_bounds()));
        result.bind_geometry<Paragraph>();
        const auto widths = layout.primary_widths();
        result.average_char_width = widths.average;
        result.max_char_width = widths.maximum;
        result.zero_width = widths.zero;
        result.missing_zero = widths.missing_zero;
        result.x_height = layout.primary_x_height();
        if (!layout.lines().is_empty()) {
            result.first_line_end = Some(Index(layout.lines()[usize()].byte_end));
            const auto &line = layout.lines()[layout.lines().len() - usize(1)];
            result.last_baseline = Some(veccss::Scalar(line.baseline));
            result.last_line = Some(veccss::Rect { line.logical.x, line.logical.y, line.logical.width, line.logical.height });
        }
        Option<vectext::VerticalLayout> columns;
        if (vertical) {
            const auto orientation = request.text_orientation == veccss::TextOrientation::Upright    ? vectext::TextOrientation::Upright
                                     : request.text_orientation == veccss::TextOrientation::Sideways ? vectext::TextOrientation::Sideways
                                                                                                     : vectext::TextOrientation::Mixed;
            columns = Some(layout.vertical_layout(orientation, request.writing_mode == veccss::WritingMode::VerticalRl));
            result.size = { columns->size.width, columns->size.height };
            result.last_baseline = None();
            result.last_line = None();
            if (request.intrinsic)
                result.ink = Some(veccss::Rect { 0, 0, result.size.width, result.size.height });
        }
        if (request.editable && columns) {
            result.caret = vertical_caret(*columns, request.cursor);
            if (request.selection.begin != request.selection.end)
                result.selection = vertical_boxes(*columns, request.selection);
        } else if (request.editable) {
            result.caret = text_caret_box(layout, request.cursor);
            if (!result.caret)
                return Err(veccss::Error::Backend);
            if (request.selection.begin != request.selection.end) {
                auto boxes = layout.range_boxes({ request.selection.begin, request.selection.end });
                if (!boxes)
                    return Err(veccss::Error::Backend);
                for (const auto &box : *boxes)
                    result.selection.push(css_rect(box.bounds));
            }
        }
        for (const auto &placed : layout.inline_boxes()) {
            const auto image = image_indices[usize(placed.object)];
            if (image != veccss::no_node)
                result.images.push({ image, css_rect(placed.ink) });
        }
        const auto append_boxes = [&](auto ranges, auto &output, bool inline_boxes) {
            for (veccss::Index i = 0; usize(i) < ranges.len(); ++i) {
                if (columns) {
                    for (const auto &box : vertical_boxes(*columns, ranges[usize(i)].range))
                        output.push({ i, box, 0 });
                    continue;
                }
                if (!for_text_boxes(layout, ranges[usize(i)].range, inline_boxes, [&](veccss::Rect rect, Scalar hanging_right) {
                        output.push({ i, rect, hanging_right });
                    }))
                    return false;
            }
            return true;
        };
        if (!append_boxes(request.links, result.links, false) || !append_boxes(request.inlines, result.inlines, true))
            return Err(veccss::Error::Backend);
        Option<TextLayout> full;
        if (ellipsis && layout.lines().len() == usize(1) && layout.lines()[usize()].logical.width > request.width) {
            shape.max_lines = 1;
            shape.overflow = vectext::TextOverflow::EllipsisIfSuffixExceedsWidth;
            shape.alignment = text_alignment(request, true);
            auto visible = document.shape_text(rstd::move(shape));
            if (!visible)
                return Err(veccss::Error::Backend);
            // CSS clips the first character when it cannot fit alongside the marker.
            if (!visible->lines().is_empty() && visible->lines()[usize()].byte_end > 0) {
                full = Some(rstd::move(layout));
                layout = visible.unwrap();
            }
        }
        if (request.preparation) {
            request.preparation->bytes = paragraph->retained_bytes();
            if (paragraph == &local && request.preparation->bytes != usize())
                request.preparation->data = Some(veccss::ParagraphPreparation::Storage::make_in(allocator.clone(), rstd::move(local)));
        }
        result.data = Some(Arc<dyn<rstd::any::Any>>::make_in(rstd::move(allocator), Paragraph { rstd::move(layout), canvas_color(request.style.color), text_colors.unwrap(), text_decorations.unwrap(), pending_images.unwrap(), glyph_shadows(request, result), rstd::move(full), rstd::move(columns) }));
        return Ok(rstd::move(result));
    }
};
}

namespace vui::rich_text_detail {
struct TextBatch {
    Canvas &canvas;
    mutable Option<Rect> bounds;

    void finish() const {
        if (bounds.take())
            canvas.restore();
    }

    void include(Rect ink) const {
        // Intersecting glyphs need the previous paragraph as their sRGB backdrop.
        if (bounds && ink.x < bounds->x + bounds->width + 1 && bounds->x < ink.x + ink.width + 1 &&
            ink.y < bounds->y + bounds->height + 1 && bounds->y < ink.y + ink.height + 1)
            finish();
        if (!bounds) {
            canvas.save_layer({ .blend_space = LayerColorSpace::Srgb });
            bounds = Some(Rect(ink));
            return;
        }
        const auto x = rstd::cmp::min(bounds->x, ink.x), y = rstd::cmp::min(bounds->y, ink.y);
        const auto right = rstd::cmp::max(bounds->x + bounds->width, ink.x + ink.width);
        const auto bottom = rstd::cmp::max(bounds->y + bounds->height, ink.y + ink.height);
        *bounds = { x, y, right - x, bottom - y };
    }
};

void apply_transform(Canvas &canvas, const veccss::BoxTransform &mapping) {
    const auto &m = mapping.linear;
    canvas.transform({ m.a, m.b, m.c, m.d, mapping.offset.x, mapping.offset.y });
}

void apply_clip(Canvas &canvas, const veccss::RoundedClip &clip) {
    if (!clip.mapping.identity())
        apply_transform(canvas, clip.mapping);
    clip_box(canvas, clip);
    if (!clip.mapping.identity())
        apply_transform(canvas, clip.mapping.inverse());
}

void draw_glyphs(Canvas &canvas, const Paragraph &data, Point point, Option<TextRange> range, Color color, TextEffects effects = {},
                 TextColors colors = {}, TextDecorations decorations = {}) {
    if (data.vertical) {
        const auto &cells = data.vertical->clusters;
        for (usize i {}; i < cells.len();) {
            const auto &cell = cells[i++];
            auto span = cell.range;
            if (range && (span.start < range->start || span.start >= range->end))
                continue;
            const auto &src = cell.source;
            const auto &dst = cell.bounds;
            Point origin {};
            if (cell.upright) {
                origin = { point.x + dst.x + (dst.width - src.width) / 2 - src.x, point.y + dst.y + (dst.height - src.height) / 2 - src.y };
            } else {
                // A continuous sideways run shares one rotation and one paint range.
                while (i < cells.len() && !cells[i].upright && cells[i].source.y == src.y &&
                       cells[i].range.start == span.end && (!range || cells[i].range.start < range->end))
                    span.end = cells[i++].range.end;
                canvas.save();
                canvas.transform({ 0, 1, -1, 0, point.x + dst.x + dst.width + src.y, point.y + dst.y - src.x });
            }
            canvas.text(TextLayout(data.layout), origin, color, effects, TextColors(colors), TextDecorations(decorations), TextInlineImages(data.inline_images), Some(TextRange(span)));
            if (!cell.upright)
                canvas.restore();
        }
        return;
    }
    // Mask and shadow runs must keep the same inline slots as their shaped layout.
    canvas.text(TextLayout(data.layout), point, color, effects, rstd::move(colors), rstd::move(decorations), TextInlineImages(data.inline_images), range);
}

void paint_paragraph(const CssPaintSink &sink, const Paragraph &data, Point point, bool grouped, Option<TextRange> range) {
    auto &canvas = sink.canvas;
    for (const auto &shadow : data.shadows) {
        const bool composite = shadow.sigma > 0 || shadow.color.a < 1;
        if (composite)
            canvas.save_layer({ .filter = blur_filter(shadow.sigma), .blend_space = vui::LayerColorSpace::Srgb });
        constexpr vui::Color clear { 0, 0, 0, 0 };
        if (shadow.spans.spans().is_empty())
            draw_glyphs(canvas, data, point, range, clear, { .shadow_offset = shadow.offset, .shadow_color = shadow.color });
        else
            draw_glyphs(canvas, data, { point.x + shadow.offset.x, point.y + shadow.offset.y }, range, clear, {}, TextColors(shadow.spans));
        if (composite)
            canvas.restore();
    }
    bool composite = sink.text_blend_space == vui::LayerColorSpace::Srgb || translucent(data.base);
    for (const auto &span : data.colors.spans())
        composite |= translucent(span.color);
    paint_color(canvas, composite && !grouped, [&] {
        draw_glyphs(canvas, data, point, range, data.base, {}, TextColors(data.colors), TextDecorations(data.decorations));
    });
}

void paint_text(const CssPaintSink &sink, const veccss::ParagraphLayout &paragraph, veccss::Point point, const TextBatch *batch = nullptr, Option<TextRange> range = {}) {
    if (!paragraph.data || paragraph.paint_opacity <= 0)
        return;
    auto data = rstd::any::downcast_ref<Paragraph>(paragraph.data->deref());
    auto &canvas = sink.canvas;
    const auto scale = paragraph.paint_scale;
    const bool layer = paragraph.paint_opacity < 1;
    const bool scoped = layer || paragraph.clip || scale != 1;
    const bool grouped = batch && data && !(*data)->vertical && !scoped && !paragraph.glyph_mask && (*data)->shadows.is_empty() &&
                         (*data)->inline_images.images().is_empty() && (*data)->decorations.spans().is_empty();
    if (grouped) {
        const auto ink = (*data)->layout.ink_bounds();
        batch->include({ point.x + ink.x, point.y + ink.y, ink.width, ink.height });
    } else if (batch)
        batch->finish();

    if (layer)
        canvas.save_layer({ .opacity = static_cast<float>(paragraph.paint_opacity), .blend_space = LayerColorSpace::Srgb });
    else if (scoped)
        canvas.save();
    if (scale != 1) {
        canvas.transform({ scale, 0, 0, scale, point.x, point.y });
        point = {};
    }
    if (paragraph.clip) {
        auto clip = canvas_rect(*paragraph.clip);
        clip.x += point.x;
        clip.y += point.y;
        canvas.clip(Shape::rectangle(clip));
    }
    constexpr Color mask { 1, 1, 1, 1 };
    const Point origin { point.x, point.y };
    if (data) {
        if (paragraph.glyph_mask)
            draw_glyphs(canvas, **data, origin, range, mask);
        else
            paint_paragraph(sink, **data, origin, grouped, range);
    } else if (auto formula = rstd::any::downcast_ref<FormulaPaint>(paragraph.data->deref())) {
        const auto ink = paragraph.glyph_mask ? mask : (*formula)->color;
        const bool composite = !paragraph.glyph_mask && (sink.text_blend_space == LayerColorSpace::Srgb || translucent(ink));
        paint_color(canvas, composite, [&] {
            (*formula)->draw(canvas, origin, ink);
        });
    }
    if (scoped)
        canvas.restore();
}

struct PaintPass {
    const CssPaintSink &sink;
    TextBatch &batch;
};
}

namespace rstd {
template <>
struct Impl<veccss::PaintSink, vui::rich_text_detail::PaintPass> : ImplBase<vui::rich_text_detail::PaintPass> {
    void fill(veccss::Rect rect, veccss::Color color, veccss::Scalar radius) const {
        self().batch.finish();
        dyn<veccss::PaintSink>::from_ref(self().sink).as_ref()->fill(rect, color, radius);
    }
    void image(ref<str> source, veccss::Rect rect, veccss::ImagePaint paint) const {
        self().batch.finish();
        dyn<veccss::PaintSink>::from_ref(self().sink).as_ref()->image(source, rect, paint);
    }
    void text(const veccss::ParagraphLayout &paragraph, veccss::Point point) const {
        vui::rich_text_detail::paint_text(self().sink, paragraph, point, &self().batch);
    }
};
}

void vui::CssPaintSink::paint(const veccss::Layout &layout, Option<veccss::Rect> viewport,
                              Option<ref<veccss::Layout::FramePaint>> frames,
                              Option<ref<veccss::Layout::BorderPaint>> borders, Option<CssTextSelection> selection) const {
    rich_text_detail::TextBatch batch { canvas };
    const auto frame = [&](veccss::NodeHandle node, veccss::Rect rect, veccss::Rect clip, veccss::Scalar opacity) {
        batch.finish();
        (**frames)(node, rect, clip, opacity);
    };
    const auto border = [&](const veccss::SolidBorder &edge) {
        batch.finish();
        if (borders) {
            (**borders)(edge);
            return;
        }
        rich_text_detail::paint_color(canvas, edge.color.alpha > 0 && edge.color.alpha < 255, [&] {
            rich_text_detail::paint_border(canvas, edge);
        });
    };
    const auto local = canvas.local_transform();
    const auto snap = [&](veccss::Rect rect) -> veccss::Rect {
        // Adjacent fills must round the same shared edge, independent of each box's width.
        const auto edge = [](Scalar value, Scalar offset, Scalar scale) {
            return f64((value + offset) * scale + 0.5).floor().to_primitive() / scale - offset;
        };
        const auto x = edge(rect.x, local.tx, pixel_scale->x);
        const auto y = edge(rect.y, local.ty, pixel_scale->y);
        const auto right = edge(rect.x + rect.width, local.tx, pixel_scale->x);
        const auto bottom = edge(rect.y + rect.height, local.ty, pixel_scale->y);
        return { x, y, right - x, bottom - y };
    };
    Option<ref<veccss::Layout::SnapBackground>> snap_background;
    if (pixel_scale && pixel_scale->x > 0 && pixel_scale->y > 0 && finite(pixel_scale->x) && finite(pixel_scale->y) &&
        local.a == 1 && local.b == 0 && local.c == 0 && local.d == 1)
        snap_background = Some(veccss::Layout::SnapBackground::from_ref(snap).as_ref());
    using Clips = veccss::Layout::ClipPaint;
    const auto push_transform = [&](const veccss::BoxTransform &mapping, Option<veccss::Rect> clip) {
        batch.finish();
        canvas.save();
        if (clip)
            canvas.clip(Shape::rectangle(rich_text_detail::canvas_rect(*clip)));
        rich_text_detail::apply_transform(canvas, mapping);
    };
    const auto push = [&](const veccss::RoundedClip &clip) {
        batch.finish();
        canvas.save();
        rich_text_detail::apply_clip(canvas, clip);
    };
    const auto pop = [&] {
        batch.finish();
        canvas.restore();
    };
    const auto mask = [&](veccss::Layout::MaskOp op) {
        batch.finish();
        switch (op) {
        case veccss::Layout::MaskOp::BeginLayer:
            canvas.save_layer({ .mask = MaskMode::Alpha, .blend_space = LayerColorSpace::Srgb });
            break;
        case veccss::Layout::MaskOp::BeginLuminance:
            canvas.save_layer({ .mask = MaskMode::Luminance });
            break;
        case veccss::Layout::MaskOp::BeginSubtract:
            canvas.save_layer({ .mask = MaskMode::InverseAlpha });
            break;
        case veccss::Layout::MaskOp::BeginExclude:
            canvas.save_layer({ .mask = MaskMode::Xor });
            break;
        case veccss::Layout::MaskOp::BeginMask:
            canvas.begin_layer_mask();
            break;
        case veccss::Layout::MaskOp::EndLayer:
            canvas.restore();
            break;
        }
    };
    const auto push_opacity = [&](veccss::Scalar opacity) {
        batch.finish();
        canvas.save_layer({ .opacity = static_cast<float>(opacity), .blend_space = LayerColorSpace::Srgb });
    };
    const auto push_filter = [&](const veccss::PaintedFilters &filters) {
        batch.finish();
        canvas.save();
        if (filters.clip)
            canvas.clip(Shape::rectangle(rich_text_detail::canvas_rect(*filters.clip)));
        const auto &m = filters.linear;
        canvas.save_layer({ .filter = rich_text_detail::css_filter(filters), .effect_transform = { m.a, m.b, m.c, m.d, 0, 0 }, .blend_space = LayerColorSpace::Srgb });
    };
    const auto pop_filter = [&] {
        batch.finish();
        canvas.restore();
        canvas.restore();
    };
    const auto backdrop = [&](const veccss::PaintedBackdrop &value) {
        batch.finish();
        canvas.save();
        if (value.clip)
            canvas.clip(Shape::rectangle(rich_text_detail::canvas_rect(*value.clip)));
        const auto shape = rich_text_detail::canvas_shape(value.box);
        if (!shape)
            rich_text_detail::clip_box(canvas, value.box);
        canvas.backdrop_blur(shape ? *shape : Shape::rectangle(rich_text_detail::canvas_rect(value.box.bounds)), value.sigma, { .opacity = value.opacity, .mirror = true, .color_space = LayerColorSpace::Srgb });
        canvas.restore();
    };
    const auto shadow = [&](const veccss::PaintedShadow &value) {
        batch.finish();
        rich_text_detail::paint_shadow(canvas, value);
    };
    const rich_text_detail::PaintPass pass { *this, batch };
    auto delegate = dyn<veccss::PaintSink>::from_ref(*this);
    auto batched = dyn<veccss::PaintSink>::from_ref(pass);
    auto sink = text_blend_space == LayerColorSpace::Srgb ? batched.as_ref() : delegate.as_ref();
    Clips clips { Clips::Push::from_ref(push).as_ref(), Clips::Pop::from_ref(pop).as_ref(), Some(Clips::PushTransform::from_ref(push_transform).as_ref()) };
    using Layout = veccss::Layout;
    const auto background = [&](veccss::Rect box, veccss::Scalar opacity) {
        batch.finish();
        canvas.rect(rich_text_detail::canvas_rect(box), selection->highlight.opacity(static_cast<float>(opacity)), 2);
    };
    const auto text_range = [&](const veccss::ParagraphLayout &line, veccss::Point point, veccss::TextRange range) {
        rich_text_detail::paint_text(*this, line, point, text_blend_space == LayerColorSpace::Srgb ? &batch : nullptr, Some(TextRange { range.begin, range.end }));
    };
    Option<Layout::TextSelectionPaint> selected;
    if (selection)
        selected = Some(Layout::TextSelectionPaint { selection->anchor, selection->cursor, Layout::TextSelectionPaint::Fill::from_ref(background).as_ref() });
    layout.paint(Layout::PaintOptions {
        .sink = sink,
        .viewport = viewport,
        .frames = frames ? Some(Layout::FramePaint::from_ref(frame).as_ref()) : None<ref<Layout::FramePaint>>(),
        .borders = Some(Layout::BorderPaint::from_ref(border).as_ref()),
        .clips = Some(clips),
        .masks = Some(Layout::MaskPaint::from_ref(mask).as_ref()),
        .snap_background = snap_background,
        .shadows = Some(Layout::ShadowPaint::from_ref(shadow).as_ref()),
        .backdrops = Some(Layout::BackdropPaint::from_ref(backdrop).as_ref()),
        .filters = Some(Layout::FilterPaint::from_ref(push_filter, pop_filter)),
        .opacity = Some(Layout::OpacityPaint::from_ref(push_opacity, pop)),
        .selection = selected,
        .text_range = Some(Layout::TextRangePaint::from_ref(text_range).as_ref()),
    });
    batch.finish();
}

namespace rstd {
using namespace vui::rich_text_detail;

auto Impl<veccss::TextBackend, vui::CssTextBackend>::layout(const veccss::TextRequest &request) const
    -> Result<veccss::ParagraphLayout, veccss::Error> {
    return TextAdapter { self().document }.layout(request);
}

void Impl<veccss::PaintSink, vui::CssPaintSink>::fill(veccss::Rect rect, veccss::Color color, veccss::Scalar radius) const {
    const auto value = canvas_color(color);
    paint_color(self().canvas, translucent(value), [&] {
        self().canvas.rect(canvas_rect(rect), value, radius);
    });
}

void Impl<veccss::PaintSink, vui::CssPaintSink>::text(const veccss::ParagraphLayout &paragraph,
                                                      veccss::Point point) const {
    paint_text(self(), paragraph, point);
}

void Impl<veccss::PaintSink, vui::CssPaintSink>::image(ref<str> source, veccss::Rect rect, veccss::ImagePaint paint) const {
    if (paint.reversed) {
        auto &canvas = self().canvas;
        canvas.save();
        canvas.transform({ -1, 0, 0, -1, 2 * rect.x + rect.width, 2 * rect.y + rect.height });
        paint.reversed = false;
        image(source, rect, paint);
        canvas.restore();
        return;
    }
    const auto modulation = vui::Color { 1, 1, 1, 1 }.opacity(static_cast<float>(paint.opacity));
    if (paint.gradient) {
        const auto &image = *paint.gradient;
        Vec<vui::GradientStop> stops;
        stops.reserve(image.stops.len());
        const auto color_at = [&](usize i) {
            const auto &stop = image.stops[i];
            return canvas_color(stop.current ? image.current : stop.color);
        };
        for (usize i {}; i < image.stops.len(); ++i) {
            const auto offset = image.stops[i].offset;
            const auto color = color_at(i);
            if (color.a > 0) {
                stops.push({ offset, color });
                continue;
            }
            // A transparent endpoint retains its neighbor's hue on each side of the stop.
            if (i > usize())
                stops.push({ offset, color_at(i - usize(1)), 0 });
            if (i + usize(1) < image.stops.len())
                stops.push({ offset, color_at(i + usize(1)), 0 });
        }
        const vui::Point start { image.start.x, image.start.y }, end { image.end.x, image.end.y };
        auto gradient = image.radius > 0
                            ? vui::Gradient::radial(start, 0, end, image.radius, stops.as_slice(), vui::GradientSpread::Pad, vui::GradientInterpolation::Srgb)
                            : vui::Gradient::linear(start, end, stops.as_slice(), vui::GradientSpread::Pad, vui::GradientInterpolation::Srgb);
        if (gradient)
            self().canvas.fill(vui::Shape::rectangle(canvas_rect(rect)), vui::GradientPaint { gradient.unwrap(), {}, modulation });
        return;
    }
    Option<vui::ImageData> pixels;
    const auto crop = paint.crop;
    const auto sampling = paint.rendering == veccss::ImageRendering::Auto ? vui::ImageSampling::Linear : vui::ImageSampling::Nearest;
    const bool clipped = crop.x != 0 || crop.y != 0 || crop.width != 1 || crop.height != 1;
    const bool snap = sampling == vui::ImageSampling::Linear && !paint.mask && !paint.local && !clipped;
    const auto &image_lookup = paint.mask && self().mask_lookup ? self().mask_lookup : self().lookup;
    const auto &vector_lookup = paint.mask && self().mask_vector ? self().mask_vector : self().vector;
    if (paint.local) {
        if (self().local) {
            auto lookup = *self().local;
            pixels = (*lookup)(*paint.local);
        }
    } else if (self().raster_lookup && crop.width > 0 && crop.height > 0) {
        const auto scale = self().pixel_scale ? *self().pixel_scale : vui::Point { 1, 1 };
        const auto transform = self().canvas.local_transform();
        auto destination = canvas_rect(rect);
        if (snap)
            destination = vecdraw::image_raster_destination(destination, transform, scale.x, scale.y);
        const auto sx = f64(transform.a * scale.x).hypot(f64(transform.b * scale.y)).to_primitive();
        const auto sy = f64(transform.c * scale.x).hypot(f64(transform.d * scale.y)).to_primitive();
        const vui::Size size { destination.width * sx / crop.width, destination.height * sy / crop.height };
        auto lookup = *self().raster_lookup;
        pixels = (*lookup)(source, paint.mask ? veccss::StyleImageUse::Mask : veccss::StyleImageUse::Background, vui::ImageRasterTarget { size, clipped, sampling });
    } else if (image_lookup) {
        auto lookup = *image_lookup;
        pixels = (*lookup)(source);
    }
    const bool vector = paint.local ? self().local_vector.is_some() : vector_lookup.is_some() || (paint.mask_reference && self().mask_reference);
    if (!pixels && vector && paint.crop.width > 0 && paint.crop.height > 0) {
        auto &canvas = self().canvas;
        const auto width = rect.width / paint.crop.width, height = rect.height / paint.crop.height;
        canvas.save();
        canvas.clip(vui::Shape::rectangle(canvas_rect(rect)));
        const auto blend = paint.mask ? vui::LayerColorSpace::LinearRgb : self().image_blend_space;
        const bool composite = paint.opacity < 1 || blend == vui::LayerColorSpace::Srgb;
        if (composite)
            canvas.save_layer({ .opacity = static_cast<float>(paint.opacity), .blend_space = blend });
        const auto target = paint.vector_viewport ? canvas_rect(*paint.vector_viewport)
                                                  : canvas_rect({ rect.x - width * paint.crop.x, rect.y - height * paint.crop.y, width, height });
        if (paint.local) {
            auto draw = *self().local_vector;
            (*draw)(canvas, *paint.local, target);
        } else {
            bool referenced = false;
            if (paint.mask_reference && self().mask_reference) {
                auto resolve = *self().mask_reference;
                referenced = (*resolve)(canvas, source, target, *paint.mask_reference);
            }
            if (!referenced && vector_lookup) {
                auto draw = *vector_lookup;
                (*draw)(canvas, source, target);
            }
        }
        if (composite)
            canvas.restore();
        canvas.restore();
    }
    if (pixels) {
        const auto width = vui::Scalar(pixels->width()), height = vui::Scalar(pixels->height());
        const auto x = crop.x * width, y = crop.y * height;
        const vui::Rect region { x, y, rstd::cmp::min(crop.width * width, width - x), rstd::cmp::min(crop.height * height, height - y) };
        if (region.width <= 0 || region.height <= 0)
            return;
        const bool composite = !paint.mask && self().image_blend_space == vui::LayerColorSpace::Srgb &&
                               (paint.opacity < 1 || !pixels->is_opaque());
        auto &canvas = self().canvas;
        if (composite)
            canvas.save_layer({ .opacity = static_cast<float>(paint.opacity), .blend_space = self().image_blend_space });
        canvas.image(pixels.unwrap(), canvas_rect(rect), region, sampling, composite ? vui::Color { 1, 1, 1, 1 } : modulation, vui::ImageEdges::All, paint.clamp_source, vui::ImageBlend::SourceOver, {}, vui::DrawColorSource::Fixed, snap);
        if (composite)
            canvas.restore();
    }
}
}

namespace vui::rich_text_detail {

auto placeholder_layout(const InlineTextPlaceholder &box, Scalar em) -> Option<veccss::InlinePlaceholder> {
    const auto baseline = box.baseline ? *box.baseline : box.height;
    const TextInlineObject object { .advance = box.width, .ascent = baseline, .descent = box.height - baseline, .unit = box.unit };
    auto scaled = object.scaled(em);
    if (!scaled)
        return None();
    const auto height = scaled->ascent + scaled->descent;
    if (scaled->advance <= 0 || height <= 0)
        return None();
    return Some(veccss::InlinePlaceholder { { scaled->advance, height }, scaled->ascent });
}

struct View {
    Rc<SelectionGroup> group;
    bool selectable {};
    RichTextDocument source;
    compose::OptionalAction<RichTextLinkAction::Signature> on_link;
    HashMap<ref<str>, ImageData> images;
    struct Slot {
        ref<str> alternate;
        veccss::InlinePlaceholder box;
        veccss::NodeId text_node;
    };
    HashMap<veccss::NodeId, Slot> placeholders;
    Vec<veccss::NodeId> child_nodes;
    Option<Arc<veccss::Layout>> placed;

    View(RichTextDocument source, const RichTextOptions &options)
        : selectable(options.selection.is_some()), source(rstd::move(source)), on_link(options.on_link) {
        if (options.selection)
            group = options.selection->group.clone();
        if (options.image)
            for (auto resource : this->source.image_sources())
                if (auto image = (*options.image)(resource))
                    images.insert(resource, rstd::move(image).unwrap());
    }

    auto revision() const -> Serial { return source.data_->revision; }

    auto inline_children(const RichTextOptions &options) -> Vec<compose::Element> {
        Vec<compose::Element> children;
        if (!options.inline_content)
            return children;
        for (const auto &span : source.data_->inline_spans) {
            auto content = (*options.inline_content)(span.name);
            if (!content)
                continue;
            auto layout = placeholder_layout(content->placeholder, source.data_->styles[usize(span.id)].font_size);
            if (!layout)
                continue;
            placeholders.insert(veccss::NodeId(span.id), Slot { span.alternate, layout.unwrap(), span.text_node });
            child_nodes.push(veccss::NodeId(span.id));
            // One concrete child per occurrence, including empty and multi-root content.
            auto body = content->children.compose(compose::Key { revision() }, UiTextValue(span.alternate));
            auto slot = compose::stack({ .modifier = compose::Modifier {}.clip(), .hit_self = false }, { rstd::move(body) });
            auto semantics = SemanticsProperties { .role = SemanticsRole::Text, .label = String::make(span.alternate) };
            children.push(compose::with_semantics(rstd::move(slot), rstd::move(semantics)).key(compose::Key { span.id }));
        }
        return children;
    }

    auto layout(UiDocument &document, Scalar width, bool unbounded) const -> Result<Arc<veccss::Layout>, UiError> {
        const CssTextBackend adapter { document };
        const auto &data = *source.data_;
        const auto lookup = [this](ref<str> url) -> Option<veccss::Size> {
            if (auto image = images.get(url)) {
                const auto size = (*image)->natural_size();
                return Some(veccss::Size { size.width, size.height });
            }
            return None();
        };
        veccss::LayoutOptions options { .inline_boxes = false, .static_controls = true, .selectable_text = selectable };
        const auto measure = [&](veccss::NodeId id, const veccss::TextStyle &style, Scalar width) -> Option<veccss::InlineContent> {
            if (auto item = placeholders.get(id))
                return Some(veccss::InlineContent { (*item)->alternate, (*item)->box, (*item)->text_node });
            if (auto formula = data.formulas.get(id))
                return Some(measure_formula(formula->get(), document, style, unbounded && (*formula)->display ? 0 : width));
            return None();
        };
        if (!data.formulas.is_empty() || !placeholders.is_empty())
            options.inline_measure = Some(veccss::LayoutOptions::InlineMeasure::from_ref(measure).as_ref());
        if (!images.is_empty())
            options.image_size = Some(veccss::LayoutOptions::ImageSize::from_ref(lookup).as_ref());
        auto result = veccss::layout(data.tree, data.styles.as_slice(), width, dyn<veccss::TextBackend>::from_ref(adapter).as_ref(), options);
        if (result.is_err())
            return Err(result.unwrap_err() == veccss::Error::Limit ? UiError::Limit : UiError::LayoutFailed);
        return Ok(Arc<veccss::Layout>::make_in(memory_allocator(MemoryKind::Text), result.unwrap()));
    }

    auto has_replacements() const -> bool { return !source.data_->formulas.is_empty() || !placeholders.is_empty(); }

    auto slot_bounds(const veccss::Layout *layout, usize index) const -> Rect {
        if (layout)
            if (auto bounds = layout->bounds(child_nodes[index]))
                return canvas_rect(*bounds);
        return {};
    }

    auto selected_text(veccss::TextBoundary anchor, veccss::TextBoundary cursor) const -> String {
        if (!placed)
            return {};
        const auto &data = *source.data_;
        auto ranges = (*placed)->text_ranges(anchor, cursor);
        return (*placed)->selection_text(data.tree, data.styles.as_slice(), ranges.as_slice(), veccss::TextExtraction::Clipboard);
    }

    auto latex(veccss::NodeId id) const -> ref<str> {
        if (auto formula = source.data_->formulas.get(id))
            return (*formula)->latex.as_str();
        return ""_str;
    }

    void activate(Serial id) const {
        if (!placed || !on_link)
            return;
        const auto layout = placed->clone();
        for (const auto &link : layout->link_occurrences())
            if (Serial(link.id) == id) {
                const auto &box = layout->links()[usize(link.boxes[usize()])];
                (*on_link)(RichTextLink { id, String::make(box.target.as_str()), String::make(link.label.as_str()) });
                return;
            }
    }
};

auto boundary(SelectionPosition position) -> veccss::TextBoundary { return { position.source, position.offset }; }
auto position(veccss::TextBoundary at) -> SelectionPosition { return { at.id, at.offset }; }
auto selection_range(Option<veccss::TextHit> hit) -> Option<SelectionRange> {
    if (!hit)
        return None();
    return Some(SelectionRange { position(hit->start), position(hit->end) });
}
struct RichSelectable {
    Rc<View> view;
    compose::OptionalAction<void(Point, const String &, const String &)> on_formula;
};
}

namespace rstd {
using namespace vui;
using namespace vui::rich_text_detail;
template <>
struct Impl<Selectable, RichSelectable> : ImplBase<RichSelectable> {
    auto revision(SelectionTarget) const -> Serial { return self().view->revision(); }
    auto extent(SelectionTarget) const -> Option<SelectionRange> {
        const auto &layout = self().view->placed;
        return layout ? selection_range((*layout)->text_extent()) : None<SelectionRange>();
    }
    auto valid(SelectionTarget, SelectionPosition at) const -> bool {
        const auto &layout = self().view->placed;
        return layout && (*layout)->valid_text_position(boundary(at));
    }
    auto before(SelectionTarget, SelectionPosition a, SelectionPosition b) const -> bool {
        const auto &layout = self().view->placed;
        return layout && (*layout)->text_before(boundary(a), boundary(b));
    }
    auto hit(SelectionTarget, Point pt, bool exact) const -> Option<SelectionPosition> {
        if (auto &layout = self().view->placed; layout)
            if (auto at = (*layout)->selection_hit({ pt.x, pt.y }, !exact))
                return Some(position(*at));
        return None();
    }
    auto text(SelectionTarget, SelectionRange range) const -> String {
        return self().view->selected_text(boundary(range.start), boundary(range.end));
    }
    auto caret(SelectionTarget, SelectionPosition at) const -> Option<Rect> {
        if (auto &layout = self().view->placed; layout)
            if (auto box = (*layout)->text_caret(boundary(at)))
                return Some(canvas_rect(*box));
        return None();
    }
    auto expand(SelectionTarget, SelectionPosition at, bool word) const -> Option<SelectionRange> {
        const auto &layout = self().view->placed;
        return layout ? selection_range((*layout)->expand_text(boundary(at), word)) : None<SelectionRange>();
    }
    auto menu(SelectionTarget, Point local, bool keyboard, Option<Serial> focused) const -> SelectionMenuInfo {
        SelectionMenuInfo result;
        const auto &view = self().view;
        if (!view->placed)
            return result;
        const auto &layout = **view->placed;
        if (keyboard && focused) {
            for (const auto &occurrence : layout.link_occurrences()) {
                if (Serial(occurrence.id) != *focused)
                    continue;
                const auto &box = layout.links()[usize(occurrence.boxes[usize()])];
                result.link = String::make(box.target.as_str());
                result.anchor = Some(Point { box.bounds.x, box.bounds.y + box.bounds.height });
                break;
            }
        } else if (!keyboard) {
            if (auto url = layout.link_at({ local.x, local.y }))
                result.link = String::make(*url);
        }
        if (self().on_formula) {
            if (auto node = layout.hit_test({ local.x, local.y })) {
                auto latex = view->latex(*node);
                if (!latex->is_empty())
                    result.action = [show = *self().on_formula, formula = String::make(latex)](Point where, const String &selection) {
                        show(where, selection, formula);
                    };
            }
        }
        return result;
    }
};
}
namespace vui::rich_text_detail {
struct RichTextMeasurement {
    Serial revision {}, fonts {};
    Scalar width {};
    Option<Arc<veccss::Layout>> layout;
    bool overflow {}, selectable {};
    Size projected_size {};
    TextLinkProjection links;

    auto resolve(const View &view, UiDocument &document, Scalar requested, bool unbounded) -> Result<Arc<veccss::Layout>, UiError> {
        if (layout && revision == view.revision() && fonts == document.text_fonts_revision() && width == requested &&
            overflow == unbounded && selectable == view.selectable)
            return Ok(layout->clone());
        layout = Some(rstd_try(view.layout(document, requested, unbounded)));
        projected_size = {};
        links = {};
        overflow = unbounded;
        selectable = view.selectable;
        revision = view.revision();
        fonts = document.text_fonts_revision();
        width = requested;
        return Ok(layout->clone());
    }

    auto project_links(Size size, bool selectable) -> Result<TextLinkProjection, UiError> {
        if (projected_size == size && links.selectable() == selectable)
            return Ok(TextLinkProjection(links));
        Vec<VisibleTextLink> regions;
        for (const auto &link : (*layout)->link_occurrences()) {
            Vec<TextRangeBox> boxes;
            for (const auto index : link.boxes) {
                const auto box = (*layout)->links()[usize(index)].bounds;
                const auto left = rstd::cmp::max(Scalar(0), box.x);
                const auto top = rstd::cmp::max(Scalar(0), box.y);
                const auto right = rstd::cmp::min(size.width, box.x + box.width);
                const auto bottom = rstd::cmp::min(size.height, box.y + box.height);
                if (left < right && top < bottom)
                    boxes.push({ 0, { left, top, right - left, bottom - top }, 0 });
            }
            if (!boxes.is_empty())
                regions.push({ Serial(link.id), {}, String::make(link.label.as_str()), rstd::move(boxes) });
        }
        Option<TextLinkProjection::HitTest> hit_test;
        if (!regions.is_empty()) {
            auto hit = [placed = layout->clone(), size](Point point) -> Option<Serial> {
                const Rect viewport { 0, 0, size.width, size.height };
                if (viewport.contains(point))
                    if (auto link = placed->link_hit({ point.x, point.y }))
                        return Some(Serial(link->id));
                return None();
            };
            hit_test = Some(TextLinkProjection::HitTest::make_in(memory_allocator(MemoryKind::Text), rstd::move(hit)));
        }
        auto projection = TextLinkProjection::from_regions(rstd::move(regions), selectable, rstd::move(hit_test));
        if (projection.is_err())
            return Err(UiError::LayoutFailed);
        links = projection.unwrap();
        projected_size = size;
        return Ok(TextLinkProjection(links));
    }
};

struct RichTextLayout {
    Rc<View> view;
    UiDocument &document;
    Rc<RichTextMeasurement> measurement;

    auto measure(LayoutMeasureContext &context, LayoutConstraints constraints) -> Result<Size, UiError> {
        auto width = constraints.max_width;
        if (!width)
            if (const auto viewport = context.parent_viewport_constraints())
                width = viewport->max_width;
        if (!width)
            return Err(UiError::InvalidValue);
        Option<Arc<veccss::Layout>> layout;
        if (*width > 0)
            layout = Some(rstd_try(measurement.get()->resolve(*view, document, *width, !constraints.max_width)));
        for (usize i {}; i < context.child_count(); ++i) {
            const auto box = view->slot_bounds(layout ? &**layout : nullptr, i);
            rstd_try(context.measure_child(i, { Some(Scalar(box.width)), Some(Scalar(box.height)), box.width, box.height }));
        }
        if (!layout)
            return Ok(Size {});
        const auto size = (*layout)->size();
        return Ok(Size { !constraints.max_width && view->has_replacements() ? (*layout)->scroll_width() : size.width, size.height });
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        auto &content = *view.get();
        Option<Arc<veccss::Layout>> layout;
        if (size.width > 0 && size.height > 0)
            layout = Some(rstd_try(measurement.get()->resolve(content, document, size.width, measurement->overflow)));
        if (!content.child_nodes.is_empty()) {
            rstd_try(context.set_clip({ true, { 0, 0, size.width, size.height }, 0 }));
            for (usize i {}; i < context.child_count(); ++i)
                rstd_try(context.arrange_child(i, content.slot_bounds(layout ? &**layout : nullptr, i)));
        }
        if (!layout) {
            content.placed = None();
            context.request_paint();
            return context.set_text_link_projection({}, content.revision());
        }

        TextLinkProjection links;
        if (content.on_link || content.selectable)
            links = rstd_try(measurement.get()->project_links(size, content.selectable));
        rstd_try(context.set_text_link_projection(rstd::move(links), content.revision()));
        content.placed = rstd::move(layout);
        context.request_paint();
        return Ok(empty {});
    }
};

struct RichTextPaint {
    Rc<View> view;
    using Node = RichTextPaint;

    auto eq(const RichTextPaint &other) const noexcept -> bool { return Rc<View>::ptr_eq(view, other.view); }
    auto ne(const RichTextPaint &other) const noexcept -> bool { return !eq(other); }
    auto create() const -> compose::ComposeResult<Node> { return Ok(Node(*this)); }
    auto update(Node &node, compose::BehaviorContext &) const -> compose::ComposeResult<empty> {
        node.view = view.clone();
        return Ok(empty {});
    }

    auto attach(compose::BehaviorContext &context, rstd::rc::Weak<RichTextPaint> receiver)
        -> compose::ComposeResult<compose::EffectLease>;

    auto paint(PaintContext &context) -> Result<empty, UiError> {
        if (!view->placed)
            return Ok(empty {});
        const auto size = context.size();
        const auto padding = context.style().layout.padding;
        const Rect content { 0, 0, size.width - 2 * padding, size.height - 2 * padding };
        if (content.width <= 0 || content.height <= 0)
            return Ok(empty {});
        auto &canvas = context.canvas();
        canvas.save();
        canvas.transform({ 1, 0, 0, 1, padding, padding });
        canvas.clip(Shape::rectangle(content));
        const auto lookup = [&](ref<str> source) -> Option<ImageData> {
            if (auto entry = view->images.get(source))
                return Some(ImageData(entry->get()));
            return None();
        };
        const CssPaintSink adapter { canvas, Some(CssPaintSink::ImageLookup::from_ref(lookup).as_ref()) };
        auto presentation = view->group.get() ? view->group->presentation(context.id()) : SelectionPresentation {};
        Option<CssTextSelection> selected;
        if (presentation.range)
            selected = Some(CssTextSelection { boundary(presentation.range->start), boundary(presentation.range->end), presentation.highlight });
        adapter.paint(**view->placed, Some(veccss::Rect { 0, 0, content.width, content.height }), {}, {}, selected);
        presentation.paint_handles(canvas);
        canvas.restore();
        return Ok(empty {});
    }
};

struct RichTextElement {
    Rc<View> view;

    auto prepare(compose::PrepareContext &context, Option<UiId> previous, NodeStyle style)
        -> compose::ComposeResult<UiNodeRef>;
};
}

namespace rstd {
using namespace vui::rich_text_detail;

template <>
struct Impl<vui::Layout, RichTextLayout> : ImplBase<RichTextLayout> {
    auto measure(vui::LayoutMeasureContext &context, vui::LayoutConstraints constraints) -> Result<vui::Size, vui::UiError> {
        return self().measure(context, constraints);
    }
    auto arrange(vui::LayoutArrangeContext &context, vui::Size size) -> Result<empty, vui::UiError> {
        return self().arrange(context, size);
    }
};
template <>
struct Impl<vui::compose::ElementAdapter, RichTextElement> : ImplBase<RichTextElement> {
    auto prepare(vui::compose::PrepareContext &context, Option<vui::UiId> previous, vui::NodeStyle style)
        -> vui::compose::ComposeResult<vui::UiNodeRef> {
        return self().prepare(context, previous, style);
    }
};
template <>
struct Impl<vui::Paint, RichTextPaint> : ImplBase<RichTextPaint> {
    auto paint(vui::PaintContext &context) -> Result<empty, vui::UiError> { return self().paint(context); }
};
}

namespace vui::rich_text_detail {
auto RichTextPaint::attach(compose::BehaviorContext &context, rstd::rc::Weak<RichTextPaint> receiver)
    -> compose::ComposeResult<compose::EffectLease> {
    auto binding = context.document().bind_paint(context.target(), rstd::move(receiver));
    if (binding.is_err())
        return Err(compose::ComposeError(compose::ComposeStage::Effect, Some(binding.unwrap_err())));
    return Ok(compose::EffectLease([binding = binding.unwrap()]() mutable {
        binding.disconnect();
    }));
}

auto RichTextElement::prepare(compose::PrepareContext &context, Option<UiId> previous, NodeStyle style)
    -> compose::ComposeResult<UiNodeRef> {
    const auto node = previous ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Custom, style);
    context.style(node, style);
    // Resolved image and placeholder sizes can change independently of the document.
    auto measurement = view->images.is_empty() && view->placeholders.is_empty()
                           ? rstd_try(context.runtime<RichTextMeasurement>([]() -> compose::ComposeResult<Rc<RichTextMeasurement>> {
                                 return Ok(rstd::rc::make_rc<RichTextMeasurement>());
                             }))
                           : rstd::rc::make_rc<RichTextMeasurement>();
    context.edit().layout(node, RichTextLayout { view.clone(), context.document(), rstd::move(measurement) });
    return Ok(node);
}
}

namespace vui::compose {
auto rich_text(RichTextDocument document, const RichTextOptions &options, source_location source) -> Element {
    using namespace rich_text_detail;
    const bool interactive = options.on_link.is_some();
    auto view = rstd::rc::make_rc<View>(rstd::move(document), options);
    auto children = view.get()->inline_children(options);
    auto result = element(RichTextElement { view.clone() }, rstd::move(children), source)
                      .behavior(RichTextPaint { view.clone() })
                      .hit_self(interactive || options.selection.is_some());
    if (options.selection) {
        if (!view->group.get())
            view.get()->group = rstd::rc::make_rc<SelectionGroup>();
        auto selection = *options.selection;
        selection.group = view->group.clone();
        auto provider = rstd::rc::make_rc_in<dyn<Selectable>>(vui::memory_allocator(vui::MemoryKind::Composition), RichSelectable { view.clone(), options.on_formula });
        result = with_selection(rstd::move(result), rstd::move(selection), rstd::move(provider));
    }
    if (!interactive)
        return result;
    return with_text_link_action(rstd::move(result), TextLinkAction([view](Serial id) {
                                     view->activate(id);
                                 }));
}
}
