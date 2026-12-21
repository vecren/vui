export module vui.js:media;
import :engine;
import :native;
import vui.compose;
import vecjs;
import vecjs.host;
#if LITO_FEAT_SVG
import vui.svg;
#endif

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::js::detail {
auto svg_available(Engine &, slice<Value>) -> Value;
auto create_svg(Engine &, slice<Value>) -> Value;
auto create_image(Engine &, slice<Value>) -> Value;
auto media_element(const JsString &, const Props &) -> cx::Element;
}

namespace vui::js::detail {
namespace {
struct ImageEnums {
    static constexpr auto describe(ImageFit *) {
        return NativeEnum<NativeCase<ImageFit::Contain, "contain">, NativeCase<ImageFit::Cover, "cover">, NativeCase<ImageFit::Fill, "fill">> {};
    }
};

#if LITO_FEAT_SVG
using SvgPicture = rstd::rc::Rc<svg::Picture>;

struct SvgPaint {
    using Node = SvgPaint;
    SvgPicture picture;
    Option<Scalar> size;
    Color color;

    auto operator==(const SvgPaint &other) const -> bool {
        return SvgPicture::ptr_eq(picture, other.picture) && size == other.size && color == other.color;
    }
    auto create() const -> cx::ComposeResult<Node> { return Ok(Node(*this)); }
    auto update(Node &node, cx::BehaviorContext &context) const -> cx::ComposeResult<empty> {
        if (node != *this) {
            node = *this;
            context.invalidate_draw();
        }
        return Ok(empty {});
    }

    auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
        auto &paint = context.paint();
        auto bounds = paint.size();
        Rect target { 0, 0, bounds.width, bounds.height };
        if (size)
            target = { (bounds.width - *size) / 2, (bounds.height - *size) / 2, *size, *size };
        return svg::draw(paint.canvas(), *picture, target, { .current_color = color });
    }
};

auto svg_element(const Props &props) -> cx::Element {
    auto picture = get_handle<SvgPicture>(*props.engine.get(), props.get("picture"_str), "expected an SvgPicture"_str).clone();
    auto size = NativeProps(props).has("size"_str) ? Some(props.number("size"_str)) : None<Scalar>();
    auto extent = size ? Size { *size, *size } : picture->intrinsic_size().unwrap_or(Size { 24, 24 });
    auto color = prop_color(props, "color"_str, rgb(0));
    return cx::native(LayoutKind::Leaf)
        .style(NodeStyleBuilder {}.width(extent.width).height(extent.height).hit_test_visible(false).build())
        .behavior(SvgPaint { rstd::move(picture), size, color });
}
#else
[[noreturn]] void unavailable() {
    error(String::make("SVG support is disabled in this VUI build"_str));
}
#endif
}

auto svg_available(Engine &, slice<Value>) -> Value {
#if LITO_FEAT_SVG
    return Value::Boolean(true);
#else
    return Value::Boolean(false);
#endif
}

auto create_svg(Engine &vm, slice<Value> args) -> Value {
#if LITO_FEAT_SVG
    cx::require(args.len() == usize(1), "createSvg expects one SVG string"_str);
    auto source = require_native(vecjs::host::decode_native<String>(args[usize()]));
    auto document = vecsvg::read(source.as_str().as_bytes());
    cx::require(document.is_ok(), "invalid SVG source"_str);
    auto picture = svg::prepare(*document);
    cx::require(picture.is_ok(), "unsupported SVG picture"_str);
    return make_handle(vm, rstd::rc::make_rc<svg::Picture>(picture.unwrap())).value();
#else
    unavailable();
#endif
}

auto create_image(Engine &vm, slice<Value> args) -> Value {
    cx::require(args.len() == usize(3), "createImage expects width, height and RGBA pixels"_str);
    auto width = require_native(vecjs::host::decode_native<u32>(args[usize()])).to_primitive();
    auto height = require_native(vecjs::host::decode_native<u32>(args[usize(1)])).to_primitive();
    cx::require(ImageData::validate_dimensions(width, height).is_ok(), "invalid image dimensions"_str);
    auto length = usize(width) * usize(height) * usize(4);
    const auto &pixels = args[usize(2)];
    cx::require(pixels.is_Object(), "expected Uint8Array pixels"_str);
    auto id = pixels.as_Object().id;
    auto &heap = vm.runtime.heap();
    auto bounds = heap.typed_array_bounds(id);
    cx::require(bounds.is_ok(), "invalid image pixel buffer"_str);
    auto view = bounds.unwrap();
    cx::require(view && !view->out_of_bounds && view->type == vecjs::binary_numeric::ElementType::Uint8,
                "expected Uint8Array pixels"_str);
    cx::require(view->length == length, "expected four bytes per pixel"_str);
    auto copied = heap.copy_bytes(id, length);
    cx::require(copied && *copied, "cannot copy image pixels"_str);
    auto image = ImageData::rgba8_srgb_owned(width, height, rstd::bytes::Bytes::from_vec(copied.unwrap().unwrap()));
    cx::require(image.is_ok(), "cannot create image"_str);
    return make_handle(vm, image.unwrap()).value();
}

auto media_element(const JsString &tag, const Props &props) -> cx::Element {
    if (tag == name("Svg"_str)) {
#if LITO_FEAT_SVG
        return svg_element(props);
#else
        unavailable();
#endif
    }
    cx::require(tag == name("Image"_str), "unknown media element"_str);
    auto fit = NativeProps(props).optional<ImageFit, ImageEnums>("fit"_str).unwrap_or(ImageFit::Contain);
    auto image = get_handle<ImageData>(*props.engine.get(), props.get("source"_str), "expected an ImageSource"_str);
    return cx::image(rstd::move(image), fit);
}
}
