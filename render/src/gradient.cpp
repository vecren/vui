module vui.render;
import :gradient;
import licolor;

using namespace rstd::prelude;

namespace vui::gpu::detail {
namespace {
auto stop_color(const GradientStop &stop, bool srgb) -> GradientWord {
    const auto color = stop.color;
    const auto straight = licolor::unpremultiply(licolor::Premultiplied<licolor::SrgbPrimaries>{
                                                     {f64(color.r), f64(color.g), f64(color.b)}, f64(color.a)})
                              .color;
    const auto alpha = color.a * stop.opacity;
    if (srgb) {
        const auto [r, g, b] = licolor::to_encoded(straight);
        return {{float(r.to_primitive()), float(g.to_primitive()), float(b.to_primitive()), alpha}};
    }
    return {
        {float(straight.r.to_primitive()), float(straight.g.to_primitive()), float(straight.b.to_primitive()), alpha}};
}
}

auto append_gradient(Vec<GradientWord> &words, const Gradient &gradient, Transform to_world, usize max_words)
    -> Result<float, Error> {
    auto inverse = to_world.inverse();
    if (!inverse)
        return Ok(0.f);
    const auto start = gradient.start(), end = gradient.end();
    const auto dx = end.x - start.x, dy = end.y - start.y;
    const auto r0 = gradient.start_radius(), r1 = gradient.end_radius();
    const auto magnitude = rstd::cmp::max(rstd::cmp::max(f64(dx).abs().to_primitive(), f64(dy).abs().to_primitive()),
                                          rstd::cmp::max(r0, r1));
    const auto scale = magnitude == 0 ? 1. : magnitude;
    const auto x = dx / scale, y = dy / scale, radius0 = r0 / scale, radius1 = r1 / scale;
    const auto distance_squared = x * x + y * y;
    const auto radius_squared = radius1 * radius1;
    const auto stops = gradient.stops();
    const auto srgb = gradient.interpolation() == GradientInterpolation::Srgb;
    const auto tangent_periodic = gradient.kind() == GradientKind::Radial && r0 == 0 && r1 > 0 &&
                                  gradient.spread() == GradientSpread::Repeat &&
                                  f64(distance_squared - radius_squared).abs().to_primitive() <= 1e-12 * radius_squared;
    const GradientWord header[]{
        {{float(inverse->a / scale), float(inverse->c / scale), float((inverse->tx - start.x) / scale),
          gradient.kind() == GradientKind::Radial ? 1.f : 0.f}},
        {{float(inverse->b / scale), float(inverse->d / scale), float((inverse->ty - start.y) / scale),
          float(static_cast<unsigned>(gradient.spread()))}},
        {{float(x), float(y), float(radius0), float(radius1)}},
        {{float(stops.len().to_primitive()), srgb ? 1.f : 0.f, tangent_periodic ? 1.f : 0.f, 0}},
    };
    for (const auto &word : header)
        for (const auto value : word.value)
            if (!finite(value))
                return Err(Error{Stage::DrawLimit});

    if (words.len() + usize(4) + stops.len() * usize(2) + usize(unsigned(tangent_periodic)) > max_words)
        return Err(Error{Stage::DrawLimit});
    const auto reference = float(words.len().to_primitive() + 1);
    for (const auto &word : header)
        words.push(GradientWord(word));
    for (const auto &stop : stops) {
        words.push(stop_color(stop, srgb));
        words.push({{float(stop.offset), 0, 0, 0}});
    }
    if (tangent_periodic) {
        // Period becomes zero outside the contact point, leaving an average over one gradient period.
        GradientWord average{};
        const usize base(static_cast<unsigned>(reference) - 1 + 4);
        const auto first = words[base];
        const auto first_offset = stops[usize()].offset;
        for (unsigned channel = 0; channel < 4; ++channel)
            average.value[channel] = float(first.value[channel] * first_offset);
        for (usize i(1); i < stops.len(); ++i) {
            const auto previous = words[base + (i - usize(1)) * usize(2)];
            const auto next = words[base + i * usize(2)];
            const auto weight = .5 * (stops[i].offset - stops[i - usize(1)].offset);
            for (unsigned channel = 0; channel < 4; ++channel)
                average.value[channel] += float((previous.value[channel] + next.value[channel]) * weight);
        }
        const auto last_index = stops.len() - usize(1);
        const auto last = words[base + last_index * usize(2)];
        const auto last_weight = 1 - stops[last_index].offset;
        for (unsigned channel = 0; channel < 4; ++channel)
            average.value[channel] += float(last.value[channel] * last_weight);
        words.push(rstd::move(average));
    }
    return Ok(float(reference));
}
}
