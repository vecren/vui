export module vui.glyph_coverage;

export namespace vui::glyph_coverage {
constexpr auto boosted(unsigned char value) -> float {
    // Quantize the default contrast to the precision of the A8 scaler.
    constexpr float contrast = 128.0f / 255.0f;
    const float coverage = float(value) / 255.0f;
    return coverage + (1.0f - coverage) * contrast * coverage;
}

constexpr auto uniform(unsigned char value) -> unsigned char {
    return static_cast<unsigned char>(boosted(value) * 255.0f + 0.5f);
}
}
