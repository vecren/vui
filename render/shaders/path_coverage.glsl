layout(std430,set=0,binding=4) readonly buffer PathEdges { vec4 edges[]; };

const uint all_path_samples = 0xffffu;

uint path_mask(uint first, uint count, bool even_odd) {
    const vec4 offsets = vec4(-0.375, -0.125, 0.125, 0.375);
    const vec4 xs = gl_FragCoord.x + offsets;
    uint mask = 0;
    for (int row = 0; row < 4; ++row) {
        const float y = gl_FragCoord.y + offsets[row];
        ivec4 winding = ivec4(0);
        for (uint edge_index = first; edge_index < first + count; ++edge_index) {
            const vec4 edge = edges[edge_index];
            const bool down = edge.y <= y && y < edge.w;
            const bool up = edge.w <= y && y < edge.y;
            if (down || up) {
                const float x = mix(edge.x, edge.z, (y - edge.y) / (edge.w - edge.y));
                winding += ivec4(lessThan(xs, vec4(x))) * (down ? 1 : -1);
            }
        }
        for (int column = 0; column < 4; ++column)
            if (even_odd ? (winding[column] & 1) != 0 : winding[column] != 0)
                mask |= 1u << (row * 4 + column);
    }
    return mask;
}

float path_coverage(uint mask) {
    return float(bitCount(mask)) / 16;
}
