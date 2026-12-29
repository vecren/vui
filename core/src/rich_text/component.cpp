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
        veccss::NodeId id;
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
        inline_spans.push({ id, *name, child.text.as_str() });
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

auto RichTextDocument::from_html(ref<str> source) -> Result<RichTextDocument, RichTextError> {
    auto html = veccss::html::parse(source);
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

struct Replacement {
    TextRange range;
    veccss::NodeId id;
    String text;
};
using Replacements = Option<Arc<Vec<Replacement>>>;

struct Paragraph {
    TextLayout layout;
    Color base;
    TextColors colors;
    TextDecorations decorations;
    TextInlineImages inline_images;
    MemoryVector<GlyphShadow> shadows;
    Replacements replacements;
};

auto for_text_boxes(const TextLayout &layout, veccss::TextRange range, bool use_font_metrics, auto visit) -> bool {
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
    auto boxes = layout.range_boxes({ range.begin, range.end });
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

auto text_range_boxes(const veccss::ParagraphLayout &line, veccss::TextRange range) -> Vec<veccss::Rect> {
    Vec<veccss::Rect> result;
    if (!line.data)
        return result;
    const auto paragraph = rstd::any::downcast_ref<Paragraph>(line.data->deref());
    if (!paragraph)
        return result;
    const auto &layout = (*paragraph)->layout;
    const auto start = layout.boundaries().snap(range.begin, TextBoundaryBias::Before);
    const auto end = layout.boundaries().snap(range.end, TextBoundaryBias::After);
    if (start && end)
        for_text_boxes(layout, { *start, *end }, true, [&](veccss::Rect rect, Scalar) {
            result.push(rstd::move(rect));
        });
    return result;
}

struct TextAdapter {
    UiDocument &document;
    bool preserve_generic_families;

    auto layout(const veccss::TextRequest &request) const -> Result<veccss::ParagraphLayout, veccss::Error> {
        auto allocator = memory_allocator(MemoryKind::Text);
        MemoryVector<vectext::TextFontSpan> fonts { allocator.clone() };
        MemoryVector<TextColorSpan> colors { allocator.clone() };
        MemoryVector<TextDecorationSpan> decorations { allocator.clone() };
        const auto family = [this](const veccss::TextStyle &style) {
            if (preserve_generic_families && !style.font_family->is_empty())
                return style.font_family;
            if (style.font_family == "serif"_str)
                return "Times New Roman"_str;
            if (style.font_family == "sans-serif"_str)
                return "Arial"_str;
            return style.font_family->is_empty() ? "sans"_str : style.font_family;
        };
        const auto base_family = family(request.style);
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
            const auto min_height = style.line_height > request.line_height ? style.line_height : 0.;
            const auto spaces = request.editable ? whitespace : text_whitespace(style.white_space);
            if (!request.editable && (span.soft_break_after || veccss::wraps_lines(style.white_space) || (span.wrap_before && *span.wrap_before)))
                unwrapped = false;
            if (spaces != whitespace || span.wrap_before || span.soft_break_after || different_family || different_axes || style.font_weight != request.style.font_weight || style.italic != request.style.italic ||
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
                             .slant_match = Some(slant(style.slant_match)) });
            }
            if (style.color != request.style.color)
                colors.push({ range, color });
            if (style.underline || style.strike) {
                constexpr Color clear { 0, 0, 0, 0 };
                decorations.push({ .range = range, .underline = style.underline ? color : clear, .strikethrough = style.strike ? color : clear });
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
            const auto ascent = image.vertical_align == veccss::VerticalAlign::Middle ? image.size.height * .6
                                                                                      : rstd::cmp::max(0., rstd::cmp::min(image.size.height, image.ascent()));
            const auto descent = image.size.height - ascent;
            objects.push({ { image.range.begin, image.range.end }, image.size.width, ascent, descent, { 0, -ascent, image.size.width, image.size.height } });
        }
        auto font_spans = vectext::TextFontSpans::create(request.text, fonts.as_slice());
        auto text_colors = TextColors::create(request.text, colors.as_slice());
        auto text_decorations = TextDecorations::create(request.text, decorations.as_slice());
        auto inline_objects = vectext::TextInlineObjects::create(request.text, objects.as_slice());
        if (!font_spans || !text_colors || !text_decorations || !inline_objects)
            return Err(veccss::Error::Backend);
        const bool minimum = request.intrinsic && request.intrinsic_width == veccss::IntrinsicWidth::MinContent && !unwrapped;
        auto width = request.intrinsic ? None<Scalar>() : Some(Scalar(request.width));
        if (minimum)
            width = Some(Scalar(0));
        MemoryVector<vectext::TextLineBand> line_bands { allocator.clone() };
        for (const auto &band : request.line_bands)
            line_bands.push({ band.bottom, band.left, band.right });
        TextRequest shape {
            .text = request.text,
            .family = base_family,
            .language = request.language,
            .size = request.style.font_size,
            .width = width,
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
            .line_advance = request.line_height > 0 && request.images.is_empty()
                                ? vectext::TextLineAdvance::ExactHeight
                                : vectext::TextLineAdvance::LineBox,
            .variations = settings(variations, request.style.font_variations),
            .variation_mode = vectext::FontVariationMode::MatchAxes,
            .line_height = request.line_height > 0 ? Some(Scalar(request.line_height)) : None<Scalar>(),
            .weight = Some(unsigned(request.style.font_weight)),
            .fallback_families = request.style.font_fallbacks,
            .overflow_alignment = Some(text_alignment(request, true)),
            .line_bands = line_bands.as_slice(),
            .first_line_indent = request.intrinsic ? 0. : request.text_indent,
            .indent_right = request.direction == veccss::Direction::Rtl,
            .trailing_empty_line = request.trailing_empty_line || request.editable,
            .spacing_trim = spacing_trim(request.style.spacing_trim),
            .soft_hyphens = request.style.hyphens != veccss::Hyphens::None,
            .allow_synthetic_weight = request.style.allow_synthetic_weight,
            .slant_match = slant(request.style.slant_match),
        };
        if (request.max_lines) {
            shape.max_lines = request.max_lines;
            shape.overflow = vectext::TextOverflow::Ellipsis;
        }
        const bool ellipsis = request.text_overflow == veccss::TextOverflow::Ellipsis;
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
        result.range_boxes = text_range_boxes;
        const auto widths = layout.primary_widths();
        result.average_char_width = widths.average;
        result.max_char_width = widths.maximum;
        result.zero_width = widths.zero;
        if (!layout.lines().is_empty()) {
            const auto &line = layout.lines()[layout.lines().len() - usize(1)];
            result.last_baseline = Some(veccss::Scalar(line.baseline));
            result.last_line = Some(veccss::Rect { line.logical.x, line.logical.y, line.logical.width, line.logical.height });
        }
        result.hit = [](const veccss::ParagraphLayout &line, veccss::Point point) -> Option<veccss::Index> {
            if (line.data) {
                if (auto paragraph = rstd::any::downcast_ref<Paragraph>(line.data->deref())) {
                    if (auto hit = (*paragraph)->layout.hit_grapheme({ point.x, point.y }))
                        return Some(veccss::Index(hit->byte_index));
                }
            }
            return None();
        };
        result.word = [](const veccss::ParagraphLayout &line, veccss::Index at) -> Option<veccss::TextRange> {
            if (line.data)
                if (auto paragraph = rstd::any::downcast_ref<Paragraph>(line.data->deref()))
                    if (auto word = (*paragraph)->layout.boundaries().word_at(at))
                        return Some(veccss::TextRange { word->range.start, word->range.end });
            return None();
        };
        if (request.editable) {
            auto cursor = layout.boundaries().snap(request.cursor, TextBoundaryBias::After);
            if (!cursor)
                return Err(veccss::Error::Backend);
            const auto caret = layout.caret(*cursor);
            if (!caret)
                return Err(veccss::Error::Backend);
            result.caret = Some(css_rect(caret->bounds));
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
                if (!for_text_boxes(layout, ranges[usize(i)].range, inline_boxes, [&](veccss::Rect rect, Scalar hanging_right) {
                        output.push({ i, rect, hanging_right });
                    }))
                    return false;
            }
            return true;
        };
        if (!append_boxes(request.links, result.links, false) || !append_boxes(request.inlines, result.inlines, true))
            return Err(veccss::Error::Backend);
        // Scroll extents and inline boxes describe the full line even when its paint is elided.
        if (ellipsis && layout.lines().len() == usize(1) && layout.lines()[usize()].logical.width > request.width) {
            shape.max_lines = 1;
            shape.overflow = vectext::TextOverflow::EllipsisIfSuffixExceedsWidth;
            shape.alignment = text_alignment(request, true);
            auto visible = document.shape_text(rstd::move(shape));
            if (!visible)
                return Err(veccss::Error::Backend);
            if (!visible->lines().is_empty() && visible->lines()[usize()].byte_end > 0)
                layout = visible.unwrap();
        }
        Vec<Replacement> values;
        for (const auto &image : request.images)
            if (image.replacement)
                values.push({ { image.range.begin, image.range.end }, image.id, String::make(image.source) });
        Replacements replacements;
        if (!values.is_empty())
            replacements = Some(Arc<Vec<Replacement>>::make_in(allocator.clone(), rstd::move(values)));
        result.data = Some(Arc<dyn<rstd::any::Any>>::make_in(rstd::move(allocator), Paragraph { rstd::move(layout), canvas_color(request.style.color), text_colors.unwrap(), text_decorations.unwrap(), pending_images.unwrap(), glyph_shadows(request, result), rstd::move(replacements) }));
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

void paint_text(const CssPaintSink &sink, const veccss::ParagraphLayout &paragraph, veccss::Point point, const TextBatch *batch = nullptr) {
    if (!paragraph.data)
        return;
    auto data = rstd::any::downcast_ref<Paragraph>(paragraph.data->deref());
    if (!data) {
        if (auto formula = rstd::any::downcast_ref<FormulaPaint>(paragraph.data->deref())) {
            if (batch)
                batch->finish();
            (*formula)->draw(sink.canvas, { point.x, point.y });
        }
        return;
    }
    auto &canvas = sink.canvas;
    bool grouped = false;
    if (batch) {
        if (!paragraph.glyph_mask && paragraph.paint_scale == 1 && (*data)->shadows.is_empty() &&
            (*data)->inline_images.images().is_empty() && (*data)->decorations.spans().is_empty()) {
            const auto ink = (*data)->layout.ink_bounds();
            batch->include({ point.x + ink.x, point.y + ink.y, ink.width, ink.height });
            grouped = true;
        } else
            batch->finish();
    }
    const auto scale = paragraph.paint_scale;
    if (paragraph.clip || scale != 1)
        canvas.save();
    if (scale != 1) {
        canvas.transform({ scale, 0, 0, scale, point.x, point.y });
        point = {};
    }
    if (paragraph.clip) {
        auto clip = canvas_rect(*paragraph.clip);
        clip.x += point.x;
        clip.y += point.y;
        canvas.clip(vui::Shape::rectangle(clip));
    }
    if (paragraph.glyph_mask) {
        canvas.text(vui::TextLayout((*data)->layout), { point.x, point.y }, vui::Color { 1, 1, 1, 1 });
        if (paragraph.clip || scale != 1)
            canvas.restore();
        return;
    }
    for (const auto &shadow : (*data)->shadows) {
        const bool composite = shadow.sigma > 0 || shadow.color.a < 1;
        if (composite)
            canvas.save_layer({ .filter = blur_filter(shadow.sigma), .blend_space = vui::LayerColorSpace::Srgb });
        constexpr vui::Color clear { 0, 0, 0, 0 };
        if (shadow.spans.spans().is_empty())
            canvas.text(vui::TextLayout((*data)->layout), { point.x, point.y }, clear, { .shadow_offset = shadow.offset, .shadow_color = shadow.color });
        else
            canvas.text(vui::TextLayout((*data)->layout), { point.x + shadow.offset.x, point.y + shadow.offset.y }, clear, {}, vui::TextColors(shadow.spans));
        if (composite)
            canvas.restore();
    }
    bool composite = sink.text_blend_space == vui::LayerColorSpace::Srgb || translucent((*data)->base);
    for (const auto &span : (*data)->colors.spans())
        composite |= translucent(span.color);
    paint_color(canvas, composite && !grouped, [&] {
        canvas.text(vui::TextLayout((*data)->layout), { point.x, point.y }, (*data)->base, {}, vui::TextColors((*data)->colors), vui::TextDecorations((*data)->decorations), vui::TextInlineImages((*data)->inline_images));
    });
    if (paragraph.clip || scale != 1)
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
                              Option<ref<veccss::Layout::BorderPaint>> borders) const {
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
    const auto transform = [&](const veccss::BoxTransform &mapping) {
        const auto &m = mapping.linear;
        canvas.transform({ m.a, m.b, m.c, m.d, mapping.offset.x, mapping.offset.y });
    };
    const auto push_transform = [&](const veccss::BoxTransform &mapping, Option<veccss::Rect> clip) {
        batch.finish();
        canvas.save();
        if (clip)
            canvas.clip(Shape::rectangle(rich_text_detail::canvas_rect(*clip)));
        transform(mapping);
    };
    const auto push = [&](const veccss::RoundedClip &clip) {
        batch.finish();
        canvas.save();
        if (!clip.mapping.identity())
            transform(clip.mapping);
        rich_text_detail::clip_box(canvas, clip);
        if (!clip.mapping.identity())
            transform(clip.mapping.inverse());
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
        case veccss::Layout::MaskOp::BeginMask:
            canvas.begin_layer_mask();
            break;
        case veccss::Layout::MaskOp::EndLayer:
            canvas.restore();
            break;
        }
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
    using Filters = veccss::Layout::FilterPaint;
    Filters filters { Filters::Push::from_ref(push_filter).as_ref(), Filters::Pop::from_ref(pop_filter).as_ref() };
    layout.paint(sink, viewport, frames ? Some(veccss::Layout::FramePaint::from_ref(frame).as_ref()) : None<ref<veccss::Layout::FramePaint>>(), Some(veccss::Layout::BorderPaint::from_ref(border).as_ref()), Some(clips), Some(veccss::Layout::MaskPaint::from_ref(mask).as_ref()), snap_background, Some(veccss::Layout::ShadowPaint::from_ref(shadow).as_ref()), Some(veccss::Layout::BackdropPaint::from_ref(backdrop).as_ref()), Some(filters));
    batch.finish();
}

namespace rstd {
using namespace vui::rich_text_detail;

auto Impl<veccss::TextBackend, vui::CssTextBackend>::layout(const veccss::TextRequest &request) const
    -> Result<veccss::ParagraphLayout, veccss::Error> {
    return TextAdapter { self().document, self().preserve_generic_families }.layout(request);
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
    const auto &image_lookup = paint.mask && self().mask_lookup ? self().mask_lookup : self().lookup;
    const auto &vector_lookup = paint.mask && self().mask_vector ? self().mask_vector : self().vector;
    if (paint.local) {
        if (self().local) {
            auto lookup = *self().local;
            pixels = (*lookup)(*paint.local);
        }
    } else if (image_lookup) {
        auto lookup = *image_lookup;
        pixels = (*lookup)(source);
    }
    const bool vector = paint.local ? self().local_vector.is_some() : vector_lookup.is_some();
    if (!pixels && vector && paint.crop.width > 0 && paint.crop.height > 0) {
        auto &canvas = self().canvas;
        const auto width = rect.width / paint.crop.width, height = rect.height / paint.crop.height;
        canvas.save();
        canvas.clip(vui::Shape::rectangle(canvas_rect(rect)));
        if (paint.opacity < 1)
            canvas.save_layer({ .opacity = static_cast<float>(paint.opacity) });
        const auto target = paint.vector_viewport ? canvas_rect(*paint.vector_viewport)
                                                  : canvas_rect({ rect.x - width * paint.crop.x, rect.y - height * paint.crop.y, width, height });
        if (paint.local) {
            auto draw = *self().local_vector;
            (*draw)(canvas, *paint.local, target);
        } else {
            auto draw = *vector_lookup;
            (*draw)(canvas, source, target);
        }
        if (paint.opacity < 1)
            canvas.restore();
        canvas.restore();
    }
    if (pixels) {
        const auto width = vui::Scalar(pixels->width()), height = vui::Scalar(pixels->height());
        const auto crop = paint.crop;
        const auto x = crop.x * width, y = crop.y * height;
        const vui::Rect region { x, y, rstd::cmp::min(crop.width * width, width - x), rstd::cmp::min(crop.height * height, height - y) };
        const auto sampling = paint.rendering == veccss::ImageRendering::Auto ? vui::ImageSampling::Linear : vui::ImageSampling::Nearest;
        if (region.width > 0 && region.height > 0)
            self().canvas.image(pixels.unwrap(), canvas_rect(rect), region, sampling, modulation);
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
    rstd::rc::Weak<ReadSelection> selection;
    bool selectable {};
    RichTextDocument source;
    compose::OptionalAction<RichTextLinkAction::Signature> on_link;
    HashMap<ref<str>, ImageData> images;
    struct Slot {
        ref<str> alternate;
        veccss::InlinePlaceholder box;
    };
    HashMap<veccss::NodeId, Slot> placeholders;
    Vec<veccss::NodeId> child_nodes;
    Option<Rc<veccss::Layout>> placed;

    View(RichTextDocument source, const RichTextOptions &options)
        : selectable(options.selection.is_some()), source(rstd::move(source)), on_link(options.on_link) {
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
            placeholders.insert(veccss::NodeId(span.id), Slot { span.alternate, layout.unwrap() });
            child_nodes.push(veccss::NodeId(span.id));
            // One concrete child per occurrence, including empty and multi-root content.
            auto body = content->children.compose(compose::Key { revision() }, UiTextValue(span.alternate));
            auto slot = compose::stack({ .modifier = compose::Modifier {}.clip(), .hit_self = false }, { rstd::move(body) });
            auto semantics = SemanticsProperties { .role = SemanticsRole::Text, .label = String::make(span.alternate) };
            children.push(compose::with_semantics(rstd::move(slot), rstd::move(semantics)).key(compose::Key { span.id }));
        }
        return children;
    }

    auto layout(UiDocument &document, Scalar width, bool unbounded) const -> Result<Rc<veccss::Layout>, UiError> {
        const CssTextBackend adapter { document };
        const auto &data = *source.data_;
        const auto lookup = [this](ref<str> url) -> Option<veccss::Size> {
            if (auto image = images.get(url)) {
                const auto size = (*image)->natural_size();
                return Some(veccss::Size { size.width, size.height });
            }
            return None();
        };
        veccss::LayoutOptions options { .inline_boxes = false, .static_controls = true };
        const auto measure = [&](veccss::NodeId id, const veccss::TextStyle &style, Scalar width) -> Option<veccss::InlineContent> {
            if (auto item = placeholders.get(id))
                return Some(veccss::InlineContent { (*item)->alternate, (*item)->box });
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
        return Ok(rstd::rc::make_rc<veccss::Layout>(result.unwrap()));
    }

    auto has_replacements() const -> bool { return !source.data_->formulas.is_empty() || !placeholders.is_empty(); }

    auto slot_bounds(const veccss::Layout *layout, usize index) const -> Rect {
        if (layout)
            if (auto bounds = layout->bounds(child_nodes[index]))
                return canvas_rect(*bounds);
        return {};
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

struct Segment {
    TextLayout layout;
    Point origin;
    Scalar scale;
    Replacements replacements;
};

struct ParagraphCollector {
    Vec<Segment> &segments;
};
}
namespace rstd {
template <>
struct Impl<veccss::PaintSink, vui::rich_text_detail::ParagraphCollector> : ImplBase<vui::rich_text_detail::ParagraphCollector> {
    void fill(veccss::Rect, veccss::Color, veccss::Scalar) const {}
    void image(ref<str>, veccss::Rect, veccss::ImagePaint) const {}
    void text(const veccss::ParagraphLayout &paragraph, veccss::Point point) const {
        if (!paragraph.data)
            return;
        auto data = rstd::any::downcast_ref<vui::rich_text_detail::Paragraph>(paragraph.data->deref());
        if (data && !(*data)->layout.text()->is_empty())
            self().segments.push({ (*data)->layout, { point.x, point.y }, paragraph.paint_scale, (*data)->replacements.clone() });
    }
};
}

namespace vui::rich_text_detail {
struct ReadSelection {
    struct Position {
        Index segment {}, byte {};
        auto operator==(const Position &) const -> bool = default;
        auto before(Position other) const -> bool {
            return segment < other.segment || (segment == other.segment && byte < other.byte);
        }
    };
    ReadSelectionOptions options;
    Rc<View> view;
    rstd::rc::Weak<ReadSelection> weak;
    UiSession *session {};
    UiId id {};
    Vec<Segment> segments;
    const veccss::Layout *projection {};
    Position anchor, cursor, menu;
    Option<String> whole;
    Binding region_paint;
    auto bind_region() -> compose::ComposeResult<empty> {
        region_paint.disconnect();
        if (options.region.get() && options.region_text) {
            auto link = options.region.get()->repaint_.connect(session->document().bindings(), [receiver = weak.clone()] {
                if (auto node = receiver.upgrade())
                    node->get()->invalidate();
            });
            if (!link)
                return Err(compose::ComposeError(compose::ComposeStage::Effect, Some(UiError::Limit)));
            region_paint = link.unwrap();
        }
        return Ok(empty {});
    }
    auto all_selected() const -> bool {
        if (!options.region_text || !options.region.get())
            return false;
        auto current = options.group->current_.upgrade();
        return current && (*current)->whole && (*current)->options.region.get() == options.region.get();
    }
    void clear_whole() {
        if (whole) {
            whole = None();
            (void)options.region.get()->repaint_.emit();
        }
    }
    Option<PointerKey> pointer;
    Point down;
    Serial last {};
    Index clicks {};
    bool dragging {}, keeping_selection {}, scroll_pending {}, handles {};
    compose::EffectLease touch_hold;
    Point drag_position;
    Option<MotionRegistration> scrolling;
    void queue_scroll() {
        if (scroll_pending)
            return;
        auto queued = session->defer_after_input([receiver = weak.clone()] {
            auto node = receiver.upgrade();
            if (!node)
                return false;
            auto &selection = *node->get();
            selection.scroll_pending = false;
            return selection.scroll();
        });
        scroll_pending = queued.is_ok();
    }
    auto sample(MotionContext &context, FrameTiming) -> Result<MotionStatus, MotionError> {
        if (!pointer || !dragging || !scrolling)
            return Ok(MotionStatus::Finished);
        queue_scroll();
        context.request_frame().unwrap();
        return Ok(MotionStatus::Running);
    }
    auto scroll() -> bool {
        if (!pointer || !dragging || session->input().captured(pointer->pointer, pointer->device) != Some(id)) {
            scrolling = None();
            return false;
        }
        auto snapshot = session->input().snapshot();
        if (!snapshot)
            return false;
        auto transform = snapshot->local_to_surface(id);
        if (!transform || !transform->inverse())
            return false;
        auto local = transform->inverse()->map(drag_position);
        auto position = snapshot->get(id)->content_position(local);
        if (!position)
            return false;
        bool changed = false;
        if (auto at = hit(*position); at && *at != cursor) {
            cursor = *at;
            invalidate();
            changed = true;
        }
        auto reveal = session->document().bring_into_view(*snapshot, id, Some(Rect { local.x, local.y, 1, 1 }));
        if (!reveal || !reveal->scrolled_viewports)
            scrolling = None();
        else if (!scrolling) {
            auto motion = session->motion().bind(weak.clone(), { .notify_end = false });
            if (motion)
                scrolling = Some(motion.unwrap());
        }
        return changed || scrolling.is_some();
    }
    Option<Serial> pending;
    Option<Serial> pressed_link;

    auto active() const -> bool { return whole || anchor != cursor; }
    void invalidate() {
        if (session)
            (void)session->document().invalidate_paint(id);
    }
    void reset() {
        clear_whole();
        handles = keeping_selection = false;
        anchor = cursor = {};
        pointer = None();
        scrolling = None();
        pressed_link = None();
        invalidate();
    }
    void release() {
        auto &current = options.group.get()->current_;
        if (auto owner = current.upgrade(); owner && owner->get() == this) {
            current = {};
            reset();
        }
        region_paint.disconnect();
        pending = None();
    }
    void claim() {
        clear_whole();
        auto &current = options.group.get()->current_;
        if (auto old = current.upgrade(); old && old->get() != this)
            old->get()->reset();
        current = weak.clone();
    }
    auto refresh() -> bool {
        if (view.get()) {
            if (!view->placed)
                return false;
            auto next = (*view->placed).get();
            if (projection != next) {
                segments.clear();
                const ParagraphCollector collector { segments };
                next->paint(dyn<veccss::PaintSink>::from_ref(collector).as_ref());
                projection = next;
            }
        } else {
            auto plain = session->document().text_placement(id);
            if (!plain)
                return false;
            segments.clear();
            segments.push({ plain->layout, plain->origin, 1 });
        }
        return !segments.is_empty();
    }
    auto valid(Position at) const -> bool {
        return usize(at.segment) < segments.len() && usize(at.byte) <= segments[usize(at.segment)].layout.text()->len();
    }
    auto hit(Point pt, bool exact = false) const -> Option<Position> {
        Scalar best {};
        Option<Position> found;
        for (usize i {}; i < segments.len(); ++i) {
            const auto &part = segments[i];
            auto x = (pt.x - part.origin.x) / part.scale, y = (pt.y - part.origin.y) / part.scale;
            const auto bounds = part.layout.logical_bounds();
            auto dx = x < bounds.x ? bounds.x - x : rstd::cmp::max(Scalar(0), x - bounds.x - bounds.width);
            auto dy = y < bounds.y ? bounds.y - y : rstd::cmp::max(Scalar(0), y - bounds.y - bounds.height);
            const auto distance = dx * dx + dy * dy;
            if (found && distance >= best)
                continue;
            auto at = part.layout.hit_grapheme({ x, y });
            if (!at || (exact && !at->inside))
                continue;
            best = distance;
            found = Some(Position { Index(i.to_primitive()), at->byte_index });
            if (distance == 0)
                break;
        }
        return found;
    }
    template <class F>
    void visit(F callback) const {
        if (!active() || !valid(anchor) || !valid(cursor))
            return;
        const bool forward = anchor.before(cursor);
        const auto a = forward ? anchor : cursor, b = forward ? cursor : anchor;
        for (Index n = a.segment; n <= b.segment; ++n) {
            const auto &part = segments[usize(n)];
            callback(part, TextRange { n == a.segment ? a.byte : 0, n == b.segment ? b.byte : Index(part.layout.text()->len().to_primitive()) });
        }
    }
    auto text() const -> String {
        if (whole)
            return whole->clone();
        String result;
        visit([&](const Segment &part, TextRange range) {
            if (auto value = part.layout.text()->get(usize(range.start), usize(range.end))) {
                if (!result.is_empty())
                    result.push_str("\n"_str);
                if (!part.replacements) {
                    result.push_str(*value);
                    return;
                }
                auto start = range.start;
                for (const auto &item : **part.replacements) {
                    if (item.range.start < start || item.range.end > range.end)
                        continue;
                    result.push_str(part.layout.text()->get(usize(start), usize(item.range.start)).unwrap());
                    result.push_str(item.text.as_str());
                    start = item.range.end;
                }
                result.push_str(part.layout.text()->get(usize(start), usize(range.end)).unwrap());
            }
        });
        return result;
    }
    void open_menu(Point point, Point local, const String &selected, const String &link) const {
        if (options.on_formula && view.get()) {
            for (const auto &part : segments) {
                if (!part.replacements)
                    continue;
                const auto x = (local.x - part.origin.x) / part.scale;
                const auto y = (local.y - part.origin.y) / part.scale;
                for (const auto &box : part.layout.inline_boxes()) {
                    const auto &ink = box.ink;
                    if (x < ink.x || x >= ink.x + ink.width || y < ink.y || y >= ink.y + ink.height)
                        continue;
                    const auto &object = part.layout.inline_objects().objects()[usize(box.object)];
                    for (const auto &item : **part.replacements) {
                        if (item.range.start != object.range.start)
                            continue;
                        auto latex = view->latex(item.id);
                        if (latex->is_empty())
                            break;
                        (*options.on_formula)(point, selected, String::make(latex));
                        return;
                    }
                }
            }
        }
        (*options.on_context)(point, selected, link);
    }
    auto grip(Position endpoint) const -> Option<Point> {
        if (!valid(endpoint))
            return None();
        const auto &part = segments[usize(endpoint.segment)];
        auto caret = part.layout.caret(endpoint.byte);
        if (!caret)
            return None();
        const auto &box = caret->bounds;
        const auto start = endpoint.before(endpoint == anchor ? cursor : anchor);
        const auto top = part.origin.y + box.y * part.scale;
        return Some(Point { part.origin.x + box.x * part.scale, start ? top + 5 : top + box.height * part.scale - 5 });
    }
    auto near_grip(Point local, Position endpoint) const -> bool {
        if (auto point = grip(endpoint)) {
            const auto dx = point->x - local.x, dy = point->y - local.y;
            return dx * dx + dy * dy <= 14 * 14;
        }
        return false;
    }
    void hold(const compose::LongPressEvent &event) {
        if (pointer || !refresh())
            return;
        const auto snapshot = session->input().snapshot();
        if (!snapshot || !snapshot->get(id))
            return;
        auto transform = snapshot->local_to_surface(id);
        if (!transform || !transform->inverse())
            return;
        down = transform->inverse()->map(event.position);
        auto local = snapshot->get(id)->content_position(down);
        if (!local)
            return;
        auto at = hit(*local);
        if (!at)
            return;
        claim();
        (void)session->input().request_focus(Some(UiId(id)));
        pointer = Some(PointerKey(event.pointer));
        dragging = false;
        handles = true;
        menu = *at;
        pressed_link = None();
        expand(*at, true);
    }
    void paint(Canvas &canvas) {
        const bool all = all_selected();
        if ((!active() && !all) || ((view.get() || all) && !refresh()))
            return;
        auto highlight = [&](const Segment &part, TextRange range) {
            if (auto boxes = part.layout.range_boxes(range))
                for (const auto &box : *boxes) {
                    auto r = box.bounds;
                    canvas.rect({ part.origin.x + r.x * part.scale, part.origin.y + r.y * part.scale, r.width * part.scale, r.height * part.scale }, options.highlight, 2);
                }
        };
        if (all) {
            for (const auto &part : segments)
                highlight(part, { 0, Index(part.layout.text()->len().to_primitive()) });
        } else
            visit(highlight);
        if (handles) {
            auto tint = options.highlight;
            tint.a = 1;
            for (const auto end : { anchor, cursor })
                if (auto point = grip(end))
                    canvas.rect({ point->x - 5, point->y - 5, 10, 10 }, tint, 5);
        }
    }
    void expand(Position at, bool word) {
        if (!valid(at))
            return;
        const auto &layout = segments[usize(at.segment)].layout;
        anchor = cursor = at;
        if (word) {
            if (auto span = layout.boundaries().word_at(at.byte)) {
                anchor.byte = span->range.start;
                cursor.byte = span->range.end;
            }
        } else {
            auto bytes = layout.text().as_bytes();
            while (anchor.byte && bytes[usize(anchor.byte - 1)] != u8('\n'))
                --anchor.byte;
            while (usize(cursor.byte) < bytes.len() && bytes[usize(cursor.byte)] != u8('\n'))
                ++cursor.byte;
        }
        invalidate();
    }
    void feedback(bool ok) {
        if (options.on_copy)
            (*options.on_copy)(ok);
    }
    void handle(EventContext &context, const RoutedEvent &event);
    auto attach(compose::BehaviorContext &context, rstd::rc::Weak<ReadSelection> receiver) -> compose::ComposeResult<compose::EffectLease>;
};
}
namespace vui {
void SelectionGroup::clear() {
    if (auto node = current_.upgrade())
        node->get()->reset();
    current_ = {};
}
auto SelectionGroup::selected() const -> bool {
    auto node = current_.upgrade();
    return node && (*node)->active();
}
auto SelectionGroup::retain_for_menu(const SelectionRegion &region) -> Option<String> {
    auto node = current_.upgrade();
    if (!node || (*node)->options.region.get() != &region || !(*node)->active())
        return None();
    auto &owner = *node->get();
    if (!owner.refresh() || !owner.valid(owner.anchor) || !owner.valid(owner.cursor)) {
        clear();
        return None();
    }
    owner.keeping_selection = true;
    return Some(owner.text());
}
auto SelectionGroup::select_paragraph() -> bool {
    auto node = current_.upgrade();
    if (!node || !node->get()->refresh())
        return false;
    node->get()->expand((*node)->menu, false);
    return selected();
}
}
namespace vui::rich_text_detail {
void ReadSelection::handle(EventContext &context, const RoutedEvent &event) {
    if (event.phase != RoutePhase::Target)
        return;
    const auto &input = event.input;
    if (input.type == EventType::ClipboardWriteResult && pending == Some(Serial(input.clipboard_request))) {
        pending = None();
        feedback(!input.clipboard_error);
        return;
    }
    if (input.type == EventType::PointerDown && input.button == PointerButton::Secondary && options.region.get()) {
        // A release-triggered menu must not lose its selection during the press.
        auto current = options.group->current_.upgrade();
        if (current && (*current)->active() && (*current)->options.region.get() == options.region.get())
            context.retain_focus_on_pointer_press();
    }
    if (input.type == EventType::FocusGained)
        keeping_selection = false;
    if (input.type == EventType::FocusLost && !keeping_selection)
        reset();
    if (input.type == EventType::KeyDown && input.key == Key::A && !input.modifiers.alt &&
        (input.modifiers.control || input.modifiers.meta) && refresh()) {
        claim();
        handles = false;
        if (options.region.get() && options.region_text) {
            whole = Some((*options.region_text)());
            (void)options.region.get()->repaint_.emit();
        }
        anchor = {};
        const auto last = segments.len() - usize(1);
        cursor = { Index(last.to_primitive()), Index(segments[last].layout.text()->len().to_primitive()) };
        invalidate();
        context.prevent_default();
        context.stop_propagation();
        return;
    }
    if (input.type == EventType::KeyDown && active() && (input.key == Key::C || input.key == Key::Escape)) {
        if (input.key == Key::Escape)
            reset();
        else if ((input.modifiers.control || input.modifiers.meta) && input.key == Key::C) {
            auto value = text();
            auto request = context.request_clipboard_write(value.as_str());
            pending = None();
            if (request && request->result.is_pending())
                pending = Some(request->id);
            else
                feedback(request.is_ok());
        } else
            return;
        context.prevent_default();
        context.stop_propagation();
        return;
    }
    if (auto request = context.context_menu_request(); request && options.on_context && refresh()) {
        Point local = context.content_position().unwrap_or(request->local);
        auto position = request->position;
        if (request->keyboard && valid(cursor)) {
            const auto &part = segments[usize(cursor.segment)];
            if (auto caret = part.layout.caret(cursor.byte)) {
                local = { part.origin.x + caret->bounds.x * part.scale, part.origin.y + (caret->bounds.y + caret->bounds.height) * part.scale };
                position = request->window_position(local);
            }
        }
        auto at = request->keyboard ? Some(Position(cursor)) : hit(local, !options.region.get());
        String link;
        if (view.get() && view->placed) {
            if (request->keyboard) {
                if (auto focused = context.focused_text_link())
                    for (const auto &occurrence : (*view->placed)->link_occurrences()) {
                        if (Serial(occurrence.id) != *focused)
                            continue;
                        const auto &box = (*view->placed)->links()[usize(occurrence.boxes[usize()])];
                        link = String::make(box.target.as_str());
                        position = request->window_position({ box.bounds.x, box.bounds.y + box.bounds.height });
                        break;
                    }
            } else if (auto url = (*view->placed)->link_at({ local.x, local.y }))
                link = String::make(*url);
        }
        if (!at && link.is_empty())
            return;
        auto retained = options.region.get() ? options.group.get()->retain_for_menu(*options.region) : None<String>();
        if (!retained) {
            claim();
            menu = at.unwrap_or(Position {});
            if (!request->keyboard && (menu.before(anchor) == menu.before(cursor)))
                reset();
            keeping_selection = true;
            if (!request->keyboard)
                (void)context.focus();
        }
        context.retain_focus_on_pointer_press();
        context.prevent_default();
        context.stop_propagation();
        open_menu(position, local, retained ? retained.unwrap() : text(), link);
        return;
    }
    PointerKey key { input.device, input.pointer };
    if (input.type == EventType::PointerDown && input.pointer_kind == PointerKind::Touch && handles && active()) {
        auto local = context.content_position().unwrap_or(event.local);
        const bool first = near_grip(local, anchor);
        if (!first && !near_grip(local, cursor)) {
            reset();
            return;
        }
        if (pointer || context.capture_pointer(PointerCaptureMode::Exclusive).is_err())
            return;
        if (first)
            rstd::swap(anchor, cursor);
        pointer = Some(key);
        down = event.local;
        dragging = false;
        (void)context.focus();
    } else if (input.type == EventType::PointerDown && input.button == PointerButton::Primary && input.pointer_kind == PointerKind::Mouse) {
        handles = false;
        if (!refresh())
            return;
        auto at = hit(context.content_position().unwrap_or(event.local));
        if (!at || context.capture_pointer(PointerCaptureMode::Exclusive).is_err())
            return;
        auto previous = options.group->current_.upgrade();
        const bool extending = input.modifiers.shift && previous && previous->get() == this && valid(anchor);
        claim();
        (void)context.focus();
        pointer = Some(key);
        dragging = false;
        auto now = input.sample_time.nanoseconds;
        auto dx = event.local.x - down.x, dy = event.local.y - down.y;
        clicks = last && now >= last && now - last < 450000000 && dx * dx + dy * dy < 25 ? clicks % 3 + 1 : 1;
        last = now;
        down = event.local;
        pressed_link = None();
        if (extending)
            cursor = *at;
        else if (clicks > 1)
            expand(*at, clicks == 2);
        else {
            anchor = cursor = *at;
            if (auto *visual = context.visual(id))
                pressed_link = visual->text_link_at(event.local);
        }
    } else if (pointer && key == *pointer) {
        if (input.type == EventType::PointerMove || input.type == EventType::PointerUp) {
            auto dx = event.local.x - down.x, dy = event.local.y - down.y;
            if (dx * dx + dy * dy >= 16)
                dragging = true;
            if (dragging) {
                if (auto at = hit(context.content_position().unwrap_or(event.local)))
                    cursor = *at;
                drag_position = input.position;
                queue_scroll();
            }
            if (input.type == EventType::PointerUp) {
                pointer = None();
                scrolling = None();
                (void)context.release_pointer();
                if (handles && options.on_context) {
                    keeping_selection = true;
                    String link;
                    if (!dragging && view.get() && view->placed) {
                        const auto local = context.content_position().unwrap_or(event.local);
                        if (auto url = (*view->placed)->link_at({ local.x, local.y }))
                            link = String::make(*url);
                    }
                    open_menu(input.position, context.content_position().unwrap_or(event.local), text(), link);
                } else if (!dragging && pressed_link && context.hit_within()) {
                    if (auto *visual = context.visual(id); visual && visual->text_link_at(event.local) == pressed_link)
                        (void)context.activate_text_link(*pressed_link);
                }
                pressed_link = None();
            }
        } else if (input.type == EventType::PointerCancel || input.type == EventType::CaptureLost) {
            pointer = None();
            scrolling = None();
            pressed_link = None();
            return;
        } else
            return;
    } else
        return;
    invalidate();
    context.prevent_default();
    context.stop_propagation();
}
}
namespace rstd {
template <>
struct Impl<vui::Behavior, vui::rich_text_detail::ReadSelection> : ImplBase<vui::rich_text_detail::ReadSelection> {
    void handle(vui::EventContext &ctx, const vui::RoutedEvent &event) { self().handle(ctx, event); }
};
template <>
struct Impl<vui::Paint, vui::rich_text_detail::ReadSelection> : ImplBase<vui::rich_text_detail::ReadSelection> {
    auto paint(vui::PaintContext &context) -> Result<empty, vui::UiError> {
        self().paint(context.canvas());
        return Ok(empty {});
    }
};
}
namespace vui::rich_text_detail {
auto ReadSelection::attach(compose::BehaviorContext &context, rstd::rc::Weak<ReadSelection> receiver) -> compose::ComposeResult<compose::EffectLease> {
    weak = receiver.clone();
    id = context.target();
    session = &context.session();
    if (auto bind = bind_region(); !bind)
        return Err(bind.unwrap_err());
    if (options.region.get() && options.on_context) {
        auto hold = compose::bind_touch_hold(context, [receiver](const compose::LongPressEvent &event) {
            if (auto node = receiver.upgrade(); node && (*node)->options.region.get() && (*node)->options.on_context)
                node->get()->hold(event);
        });
        if (!hold)
            return Err(hold.unwrap_err());
        touch_hold = hold.unwrap();
    }
    auto detach = [receiver] {
        if (auto node = receiver.upgrade()) {
            node->get()->touch_hold.close();
            node->get()->release();
            node->get()->session = nullptr;
        }
    };
    if (view.get()) {
        view.get()->selection = receiver.clone();
        return Ok(compose::EffectLease(detach));
    }
    auto binding = context.document().bind_paint(id, receiver.clone());
    if (!binding)
        return Err(compose::ComposeError(compose::ComposeStage::Effect, Some(binding.unwrap_err())));
    auto layout = context.document().on_text_layout_changed(id, [receiver](const Option<TextLayout> &) {
        if (auto node = receiver.upgrade(); node && (*node)->active())
            node->get()->refresh();
    });
    if (!layout)
        return Err(compose::ComposeError(compose::ComposeStage::Effect, Some(layout.unwrap_err())));
    return Ok(compose::EffectLease([a = binding.unwrap(), b = layout.unwrap(), detach]() mutable {
        a.disconnect();
        b.disconnect();
        detach();
    }));
}
struct SelectionBehavior {
    using Node = ReadSelection;
    ReadSelectionOptions options;
    Rc<View> view;
    auto create() const -> compose::ComposeResult<Node> { return Ok(Node { options, view.clone() }); }
    auto update(Node &node, compose::BehaviorContext &) const -> compose::ComposeResult<empty> {
        const bool changed = node.options.group.get() != options.group.get() ||
                             node.options.region.get() != options.region.get();
        const bool rebind = changed || bool(node.options.region_text) != bool(options.region_text);
        if (changed)
            node.release();
        node.options = options;
        if (rebind && node.session)
            if (auto bind = node.bind_region(); !bind)
                return Err(bind.unwrap_err());
        node.view = view.clone();
        node.projection = nullptr;
        if (view.get())
            node.view.get()->selection = node.weak.clone();
        return Ok(empty {});
    }
};

struct RichTextMeasurement {
    Serial revision {}, fonts {};
    Scalar width {};
    Rc<veccss::Layout> layout;
    bool overflow {};

    auto resolve(const View &view, UiDocument &document, Scalar requested, bool unbounded) -> Result<Rc<veccss::Layout>, UiError> {
        if (layout.get() && revision == view.revision() && fonts == document.text_fonts_revision() && width == requested && overflow == unbounded)
            return Ok(layout.clone());
        layout = rstd_try(view.layout(document, requested, unbounded));
        overflow = unbounded;
        revision = view.revision();
        fonts = document.text_fonts_revision();
        width = requested;
        return Ok(layout.clone());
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
        Rc<veccss::Layout> layout;
        if (*width > 0)
            layout = rstd_try(measurement.get()->resolve(*view, document, *width, !constraints.max_width));
        for (usize i {}; i < context.child_count(); ++i) {
            const auto box = view->slot_bounds(layout.get(), i);
            rstd_try(context.measure_child(i, { Some(Scalar(box.width)), Some(Scalar(box.height)), box.width, box.height }));
        }
        if (!layout.get())
            return Ok(Size {});
        const auto size = layout->size();
        return Ok(Size { !constraints.max_width && view->has_replacements() ? layout->scroll_width() : size.width, size.height });
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        auto &content = *view.get();
        Rc<veccss::Layout> layout;
        if (size.width > 0 && size.height > 0)
            layout = rstd_try(measurement.get()->resolve(content, document, size.width, measurement->overflow));
        if (!content.child_nodes.is_empty()) {
            rstd_try(context.set_clip({ true, { 0, 0, size.width, size.height }, 0 }));
            for (usize i {}; i < context.child_count(); ++i)
                rstd_try(context.arrange_child(i, content.slot_bounds(layout.get(), i)));
        }
        if (!layout.get()) {
            content.placed = None();
            context.request_paint();
            return context.set_text_link_projection({}, content.revision());
        }

        TextLinkProjection links;
        if (content.on_link || content.selectable) {
            Vec<VisibleTextLink> regions;
            for (const auto &link : layout->link_occurrences()) {
                Vec<TextRangeBox> boxes;
                for (const auto index : link.boxes) {
                    const auto box = layout->links()[usize(index)].bounds;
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
            auto projection = TextLinkProjection::from_regions(rstd::move(regions), content.selectable);
            if (projection.is_err())
                return Err(UiError::LayoutFailed);
            links = projection.unwrap();
        }
        rstd_try(context.set_text_link_projection(rstd::move(links), content.revision()));
        content.placed = Some(rstd::move(layout));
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
        adapter.paint(**view->placed, Some(veccss::Rect { 0, 0, content.width, content.height }));
        if (auto selection = view->selection.upgrade())
            selection->get()->paint(canvas);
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
auto selectable_text(UiTextValue value, const ReadSelectionOptions &options, source_location source) -> Element {
    auto semantics = SemanticsProperties { .role = SemanticsRole::Text, .label = String::make(value.text()), .merge_descendants = true };
    return with_semantics(with_pointer_cursors(focusable(text(rstd::move(value), source).hit_self(true).behavior(rich_text_detail::SelectionBehavior { options, {} })), { Some(CursorShape::Text), Some(CursorShape::Text) }), rstd::move(semantics));
}
auto rich_text(RichTextDocument document, const RichTextOptions &options, source_location source) -> Element {
    using namespace rich_text_detail;
    const bool interactive = options.on_link.is_some();
    auto view = rstd::rc::make_rc<View>(rstd::move(document), options);
    auto children = view.get()->inline_children(options);
    auto result = element(RichTextElement { view.clone() }, rstd::move(children), source)
                      .behavior(RichTextPaint { view.clone() })
                      .hit_self(interactive || options.selection.is_some());
    if (options.selection)
        result = with_pointer_cursors(focusable(rstd::move(result).behavior(SelectionBehavior { *options.selection, view.clone() })), { Some(CursorShape::Text), Some(CursorShape::Text) });
    if (!interactive)
        return result;
    return with_text_link_action(rstd::move(result), TextLinkAction([view](Serial id) {
                                     view->activate(id);
                                 }));
}
}
