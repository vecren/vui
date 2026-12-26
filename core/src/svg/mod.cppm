export module vui.svg;

#if LITO_FEAT_SVG
export import vui;
export import vecdraw.svg;

using namespace rstd::prelude;

export namespace vui::svg {
using namespace vecdraw::svg;
using vecdraw::svg::draw;
inline auto prepare(const vecsvg::Document &document) -> Result<Picture, UiError> {
    return vecdraw::svg::prepare(document).map_err([](DrawError error) {
        return rstd::into<UiError>(error);
    });
}
inline auto prepare_path(slice<vecsvg::PathCommand> commands) -> Result<Path, UiError> {
    return vecdraw::svg::prepare_path(commands).map_err([](DrawError error) {
        return rstd::into<UiError>(error);
    });
}
inline auto draw(vui::Canvas &canvas, const Picture &picture, Rect target, DrawOptions options = {})
    -> Result<empty, UiError> {
    return vecdraw::svg::draw(canvas, picture, target, options).map_err([](DrawError error) {
        return rstd::into<UiError>(error);
    });
}
}
#endif
