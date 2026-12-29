module vui.rich_text:math;
import vui;
import vectext.math;
import lilatexto;
import veccss;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::sync::Arc;
namespace vui::rich_text_detail {
namespace math = vectext::math;

struct Formula {
    Option<lilatexto::Expression> expression;
    String source, latex;
    bool display {};
};

struct MathReader {
    const veccss::Document &tree;
    lilatexto::Expression expr;
    String source;
    usize bytes {};

    auto token(const veccss::Node &node) -> Option<String> {
        String out;
        for (auto id : node.children) {
            const auto &part = tree.node(id);
            if (!part.is_text())
                return None();
            bytes += part.text.len();
            if (bytes > usize(lilatexto::max_bytes))
                return None();
            out.push_str(part.text.as_str());
        }
        return Some(rstd::move(out));
    }

    auto read(veccss::NodeId id, Index depth) -> Index {
        using lilatexto::Kind;
        if (depth > lilatexto::max_depth)
            return lilatexto::max_nodes;
        const auto &element = tree.node(id);
        auto tag = element.name.as_str();
        lilatexto::Node n { Kind::Row };
        if (tag == "mi"_str || tag == "mn"_str || tag == "mo"_str || tag == "mtext"_str) {
            auto value = token(element);
            if (!value)
                return lilatexto::max_nodes;
            n.kind = tag == "mi"_str ? Kind::Identifier : tag == "mn"_str ? Kind::Number
                                                      : tag == "mo"_str   ? Kind::Operator
                                                                          : Kind::Text;
            n.value = value.unwrap();
            const auto text = n.value.as_str();
            source.push_str(text);
            auto variant = element.attribute("mathvariant"_str).unwrap_or(""_str);
            if (variant == "italic"_str || (variant->is_empty() && n.kind == Kind::Identifier && text->len() == usize(1)))
                n.variant = lilatexto::Variant::Italic;
            if (variant == "bold"_str)
                n.variant = lilatexto::Variant::Bold;
            if (variant == "double-struck"_str)
                n.variant = lilatexto::Variant::DoubleStruck;
            if (n.kind == Kind::Operator) {
                n.movable_limits = text == "∑"_str || text == "∏"_str;
                n.large = n.movable_limits || text == "∫"_str;
                const bool fence = text == "("_str || text == ")"_str || text == "["_str || text == "]"_str ||
                                   text == "{"_str || text == "}"_str;
                n.stretchy = element.attribute("stretchy"_str).unwrap_or(fence ? "true"_str : "false"_str) == "true"_str;
            }
            return expr.add(rstd::move(n));
        }
        if (tag == "mfrac"_str)
            n.kind = Kind::Fraction;
        else if (tag == "msqrt"_str)
            n.kind = Kind::Sqrt;
        else if (tag == "mroot"_str)
            n.kind = Kind::Root;
        else if (tag == "msub"_str)
            n.kind = Kind::Sub;
        else if (tag == "msup"_str)
            n.kind = Kind::Sup;
        else if (tag == "msubsup"_str)
            n.kind = Kind::SubSup;
        else if (tag == "munder"_str)
            n.kind = Kind::Under;
        else if (tag == "mover"_str)
            n.kind = Kind::Over;
        else if (tag == "munderover"_str)
            n.kind = Kind::UnderOver;
        else if (tag == "mtable"_str)
            n.kind = Kind::Table;
        else if (tag == "mtr"_str)
            n.kind = Kind::TableRow;
        else if (tag == "mtd"_str)
            n.kind = Kind::Cell;
        else if (tag == "mspace"_str)
            n.kind = Kind::Space;
        else if (tag != "math"_str && tag != "mrow"_str && tag != "mstyle"_str && tag != "semantics"_str)
            return lilatexto::max_nodes;
        if (auto display = element.attribute("displaystyle"_str))
            n.display = Some(*display == "true"_str);
        for (auto child : element.children) {
            const auto &part = tree.node(child);
            if (part.is_text()) {
                for (auto c : part.text.as_str()->as_bytes())
                    if (c != u8(' ') && c != u8('\t') && c != u8('\r') && c != u8('\n'))
                        return lilatexto::max_nodes;
                continue;
            }
            if (part.name.as_str() == "annotation"_str && tag == "semantics"_str)
                continue;
            auto item = read(child, depth + 1);
            if (item == lilatexto::max_nodes)
                return item;
            n.children.push(Index(item));
        }
        return expr.add(rstd::move(n));
    }

    auto parse(veccss::NodeId root) -> Formula {
        const auto &node = tree.node(root);
        Formula value;
        value.display = node.attribute("display"_str).unwrap_or(""_str) == "block"_str;
        const auto alt = node.attribute("alttext"_str);
        // A TeX-only annotation is an alternative input to the same presentation tree.
        if (node.children.len() == usize(1)) {
            const auto &annotation = tree.node(node.children[usize()]);
            if (annotation.name.as_str() == "annotation"_str &&
                annotation.attribute("encoding"_str).unwrap_or(""_str) == "application/x-tex"_str) {
                if (auto latex = token(annotation)) {
                    value.latex = latex.unwrap();
                    value.expression = lilatexto::parse(value.latex.as_str());
                }
                value.source = alt ? String::make(*alt) : value.latex.clone();
                return value;
            }
        }
        expr.root = read(root, 0);
        if (expr.root != lilatexto::max_nodes)
            value.expression = Some(rstd::move(expr));
        value.source = alt ? String::make(*alt) : rstd::move(source);
        return value;
    }
};

struct FormulaPaint {
    math::Layout layout;
    Color color;
    Scalar scale;
    void draw(Canvas &canvas, Point origin, Color ink) const {
        canvas.save();
        canvas.transform({ scale, 0, 0, scale, origin.x, origin.y });
        for (const auto &run : layout.runs) {
            const Point at { run.origin.x, run.origin.y };
            if (run.scale_y == 1) {
                canvas.text(TextLayout(run.text), at, ink);
            } else {
                canvas.save();
                canvas.transform({ 1, 0, 0, run.scale_y, at.x, at.y });
                canvas.text(TextLayout(run.text), {}, ink);
                canvas.restore();
            }
        }
        for (auto line : layout.rules)
            canvas.fill(Shape::rectangle({ line.x, line.y, line.width, line.height }), ink);
        canvas.restore();
    }
};

auto measure_formula(const Formula &formula, UiDocument &document, const veccss::TextStyle &style,
                     Scalar width) -> veccss::InlineContent {
    const auto text = formula.source.as_str();
    if (!formula.expression)
        return veccss::InlineContent(text);
    const auto shape = [&](vectext::TextRequest req) {
        return document.shape_text(rstd::move(req)).ok();
    };
    auto layout = math::layout(*formula.expression, { style.font_size, formula.display }, math::Shape::from_ref(shape).as_ref());
    if (!layout)
        return veccss::InlineContent(text);
    const auto scale = width > 0 && width < layout->width ? width / layout->width : 1.;
    const auto c = style.color;
    auto color = Color::from_srgba8(c.red, c.green, c.blue, c.alpha).unwrap();
    veccss::ParagraphLayout line { .size = { layout->width * scale, (layout->ascent + layout->descent) * scale },
                                   .last_baseline = Some(layout->ascent * scale) };
    auto memory = memory_allocator(MemoryKind::Text);
    line.data = Some(Arc<dyn<rstd::any::Any>>::make_in(memory.clone(), FormulaPaint { layout.unwrap(), color, scale }));
    return { text, Arc<veccss::ParagraphLayout>::make_in(rstd::move(memory), rstd::move(line)) };
}
}
