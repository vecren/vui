module vui.host;
import :platform.linux.menu;
import :desktop;
import vui;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::host::detail {
namespace {
constexpr int padding = 4, line_height = 32, gutter = 28, trailing = 12;
void mask_text(Vec<u8> &mask, const vectext::TextLayout &layout, int x, int width, int scale) {
    const int height = line_height * scale;
    const int top = int(__builtin_round((line_height - layout.logical_bounds().height) * scale * .5));
    for (const auto &glyph : layout.glyphs()) {
        if (!glyph.drawable)
            continue;
        auto bitmap = layout.fonts()[usize(glyph.font)].rasterize(glyph.glyph, scale);
        if (!bitmap)
            continue;
        const int left = x * scale + int(__builtin_round(glyph.position.x * scale + bitmap->origin.x));
        const int y0 = top + int(__builtin_round(glyph.position.y * scale + bitmap->origin.y));
        for (int y = 0; y < int(bitmap->height); ++y) {
            if (y0 + y < 0 || y0 + y >= height)
                continue;
            for (int col = 0; col < int(bitmap->width); ++col) {
                if (left + col < 0 || left + col >= width)
                    continue;
                auto index = usize((y0 + y) * width + left + col);
                mask[index] = u8(rstd::cmp::max(mask.as_slice()[index].to_primitive(), bitmap->coverage[usize(y * bitmap->width + col)]));
            }
        }
    }
}
}
auto LinuxMenu::open(Serial request, const NativeMenu &menu, Index max_height, Index scale) -> DesktopResult {
    if (!max_height || scale < 1 || scale > 4 || request_)
        return Err(DesktopPortalError::InvalidArgument);
    vectext::SystemTextService fonts;
    width_ = 120;
    scale_ = scale;
    Vec<Option<vectext::TextLayout>> labels;
    for (const auto &item : menu.items) {
        if (!item.id) {
            labels.push(None());
            continue;
        }
        auto layout = fonts.layout({ .text = item.label.as_str(), .size = 14, .width = Some(Scalar(360 - gutter - trailing)), .wrap = vectext::TextWrap::None, .max_lines = 1, .overflow = vectext::TextOverflow::Ellipsis });
        if (!layout)
            return Err(DesktopPortalError::Failed);
        const auto w = Index(__builtin_ceil(layout->logical_bounds().width)) + gutter + trailing;
        width_ = rstd::min(Index(360), rstd::cmp::max(width_, w));
        labels.push(Some(rstd::move(*layout)));
    }
    auto check = fonts.layout({ .text = "✓"_str, .size = 14 });
    content_ = padding;
    const int stride = width_ * scale_;
    for (usize i; i < labels.len(); ++i) {
        const auto &item = menu.items[i];
        Row row { item.enabled ? item.id : 0, item.checked, content_, item.id ? line_height : 9 };
        if (labels[i]) {
            row.mask.resize(usize(stride * scale_ * line_height), u8());
            mask_text(row.mask, *labels[i], gutter, stride, scale_);
            if (row.checked && check)
                mask_text(row.mask, *check, 9, stride, scale_);
        }
        content_ += row.height;
        rows_.push(rstd::move(row));
    }
    content_ += padding;
    height_ = rstd::min(Index(content_), max_height);
    pixels_.resize(usize(stride * height_ * scale_), rstd::uint32_t {});
    request_ = request;
    draw();
    return Ok(empty {});
}
void LinuxMenu::draw() {
    const int w = width_ * scale_, h = height_ * scale_, scale = scale_;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            pixels_[usize(y * w + x)] = x < scale || x >= w - scale || y < scale || y >= h - scale ? 0xffadb0b5u : 0xfffafafcu;
    for (usize i; i < rows_.len(); ++i) {
        const auto &row = rows_[i];
        const int y0 = (row.top - offset_) * scale;
        if (y0 >= h || y0 + row.height * scale <= 0)
            continue;
        auto bg = int(i.to_primitive()) == selected_ ? 0xffd3e5fcu : 0xfffafafcu;
        const unsigned fg = row.id ? 29 : 142;
        for (int dy = 0; dy < row.height * scale; ++dy) {
            const int y = y0 + dy;
            if (y < scale || y >= h - scale)
                continue;
            for (int x = padding * scale; x < w - padding * scale; ++x) {
                auto &pixel = pixels_[usize(y * w + x)];
                if (row.mask.is_empty()) {
                    if (dy / scale == 4)
                        pixel = 0xffd2d4d9u;
                    continue;
                }
                const unsigned alpha = row.mask[usize(dy * w + x)].to_primitive();
                auto channel = [&](int shift) {
                    return ((((bg >> shift) & 255) * (255 - alpha) + fg * alpha + 127) / 255) << shift;
                };
                pixel = 0xff000000u | channel(16) | channel(8) | channel(0);
            }
        }
    }
}
auto LinuxMenu::hit(Point p) const -> int {
    if (p.x < 0 || p.x >= width_ || p.y < 0 || p.y >= height_)
        return -1;
    for (usize i; i < rows_.len(); ++i) {
        const auto &row = rows_[i];
        if (row.id && p.y + offset_ >= row.top && p.y + offset_ < row.top + row.height)
            return int(i.to_primitive());
    }
    return -1;
}
void LinuxMenu::select(int from, int step) {
    const int count = rows_.len().to_primitive();
    for (int i = 0; i < count; ++i) {
        from = (from + step + count) % count;
        const auto &row = rows_[usize(from)];
        if (!row.id)
            continue;
        selected_ = from;
        if (row.top < offset_)
            offset_ = row.top - padding;
        if (row.top + row.height > offset_ + int(height_))
            offset_ = row.top + row.height + padding - int(height_);
        break;
    }
}
auto LinuxMenu::input(const InputEvent &event) -> bool {
    if (done_)
        return false;
    const auto before = selected_, offset = offset_;
    auto activate = [&] {
        if (selected_ >= 0) {
            action_ = rows_[usize(selected_)].id;
            done_ = true;
        }
    };
    switch (event.type) {
    case EventType::PointerMove:
        selected_ = hit(event.position);
        break;
    case EventType::PointerDown:
        if (event.position.x < 0 || event.position.x >= width_ || event.position.y < 0 || event.position.y >= height_)
            cancel();
        else if (event.button == PointerButton::Primary)
            pressed_ = selected_ = hit(event.position);
        break;
    case EventType::PointerUp:
        if (event.button == PointerButton::Primary) {
            selected_ = hit(event.position);
            if (pressed_ == selected_)
                activate();
            pressed_ = -1;
        }
        break;
    case EventType::Wheel: {
        auto delta = event.scroll_delta.y * (event.scroll_unit == ScrollUnit::Lines ? line_height : 1);
        offset_ = int(rstd::min(Scalar(content_ - height_), rstd::cmp::max(Scalar(0), Scalar(offset_) + delta)));
        selected_ = hit(event.position);
        break;
    }
    case EventType::KeyDown:
        switch (event.key) {
        case Key::Escape:
            cancel();
            break;
        case Key::Space:
        case Key::Enter:
            activate();
            break;
        case Key::Home:
            select(-1, 1);
            break;
        case Key::End:
            select(0, -1);
            break;
        case Key::Down:
            select(selected_, 1);
            break;
        case Key::Up:
            select(selected_ < 0 ? 0 : selected_, -1);
            break;
        case Key::Tab:
            select(selected_ < 0 && event.modifiers.shift ? 0 : selected_, event.modifiers.shift ? -1 : 1);
            break;
        default:
            break;
        }
        break;
    default:
        break;
    }
    if (done_ || (before == selected_ && offset == offset_))
        return false;
    draw();
    return true;
}
}
