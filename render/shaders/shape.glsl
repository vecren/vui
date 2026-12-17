float coverage(float distance) {
    return clamp(0.5 - distance / max(fwidth(distance), 0.0001), 0, 1);
}

float box_distance(vec2 delta, vec2 half_size, float kind, vec4 radii) {
    float radius = 0;
    if (kind == 1) {
        if (delta.y < 0)
            radius = delta.x < 0 ? radii.x : radii.y;
        else
            radius = delta.x < 0 ? radii.w : radii.z;
    }
    vec2 q = abs(delta) - (half_size - radius);
    return length(max(q, 0)) + min(max(q.x, q.y), 0) - radius;
}

bool axis_aligned(vec2 row0, vec2 row1) {
    return (row0.y == 0 && row1.x == 0) || (row0.x == 0 && row1.y == 0);
}

float shape_coverage(vec2 p, vec4 rect, float kind, vec4 radii, bool aligned) {
    if (any(lessThanEqual(rect.zw, vec2(0))))
        return 0;
    if (aligned && (kind == 0 || (kind == 1 && all(equal(radii, vec4(0)))))) {
        // A distance derivative across a corner mixes two independent edges.
        vec2 pixel = max(fwidth(p), vec2(1e-6));
        vec2 q = p - rect.xy;
        // Computing both endpoints in local space loses precision inside large fills.
        vec2 overlap = min(min(q, rect.zw - q) + 0.5 * pixel, rect.zw);
        vec2 alpha = clamp(overlap / pixel, 0, 1);
        return alpha.x * alpha.y;
    }
    vec2 half_size = rect.zw * 0.5;
    vec2 delta = p - rect.xy - half_size;
    vec2 distance_to_center = abs(delta);
    if (kind == 2) {
        vec2 radius = max(half_size, vec2(1.17549435e-38));
        vec2 unit = min(distance_to_center / radius, vec2(4));
        float alpha = coverage(length(unit) - 1);
        // Keep the ellipse's AA footprint within the conservative clip bounds.
        vec2 limit = half_size + 2 * fwidth(p);
        return all(lessThanEqual(distance_to_center, limit)) ? alpha : 0;
    }
    return coverage(box_distance(delta, half_size, kind, radii));
}

float shape_coverage(vec2 p, vec4 rect, float kind, vec4 radii) {
    return shape_coverage(p, rect, kind, radii, axis_aligned(pc.row0.xy, pc.row1.xy));
}
