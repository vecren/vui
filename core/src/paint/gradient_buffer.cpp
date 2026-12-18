module vui;
import :paint.gradient_buffer;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::gpu {
auto encode_gradient(MemoryVector<GradientWord> &words, const Gradient &gradient, Transform to_world, usize max_words)
    -> Result<float, GradientLimit> {
    const auto mapping = gradient.mapping(to_world);
    if (!mapping)
        return Ok(0.f);
    const auto &t = mapping->to_gradient;
    const auto stops = gradient.stops();
    const auto srgb = gradient.interpolation() == GradientInterpolation::Srgb;
    const auto tangent_periodic = mapping->tangent_periodic;
    const Scalar coefficients[4][4] {
        { t.a, t.c, t.tx, gradient.kind() == GradientKind::Radial ? 1. : 0. },
        { t.b, t.d, t.ty, Scalar(static_cast<unsigned>(gradient.spread())) },
        { mapping->direction.x, mapping->direction.y, mapping->start_radius, mapping->end_radius },
        { Scalar(stops.len().to_primitive()), srgb ? 1. : 0., tangent_periodic ? 1. : 0., 0 },
    };
    GradientWord header[4];
    for (Index row {}; row < 4; ++row) {
        for (Index col {}; col < 4; ++col) {
            const auto value = coefficients[row][col];
            auto &encoded = header[row].value[col];
            encoded = static_cast<float>(value);
            if (!finite(encoded))
                return Err(GradientLimit { "gradient_coefficient_magnitude"_str, f64(value).abs(), f32::MAX.as_cast<f64>() });
        }
    }

    const auto required = words.len() + usize(4) + stops.len() * usize(2) + usize(unsigned(tangent_periodic));
    if (required > max_words)
        return Err(GradientLimit { "gradient_buffer_words"_str, required.as_cast<f64>(), max_words.as_cast<f64>() });
    const auto reference = float(words.len().to_primitive() + 1);
    for (const auto &word : header)
        words.push(GradientWord(word));
    for (const auto &stop : stops) {
        const auto color = stop.channels(gradient.interpolation());
        words.push({ { color.r, color.g, color.b, color.a } });
        words.push({ { float(stop.offset), 0, 0, 0 } });
    }
    if (tangent_periodic) {
        // Period becomes zero outside the contact point, leaving an average over one gradient period.
        GradientWord average {};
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
