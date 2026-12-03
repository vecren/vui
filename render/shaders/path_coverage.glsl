layout(std430,set=0,binding=4) readonly buffer PathTiles { vec4 path_words[]; };

const uint all_path_samples = 0xffffu;
const int path_tile_size = 16;
const uint path_tile_empty = 0u;
const uint path_tile_full = 1u;
const uint path_tile_variable_winding = 3u;

uint path_mask(uint first, bool even_odd) {
    const vec4 header = path_words[first];
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const ivec2 tile = pixel / path_tile_size - ivec2(header.xy);
    const ivec2 size = ivec2(header.zw);
    if (any(lessThan(tile, ivec2(0))) || any(greaterThanEqual(tile, size)))
        return 0u;

    const vec4 entry = path_words[first + 1u + uint(tile.y * size.x + tile.x)];
    const uint kind = uint(entry.x);
    if (kind == path_tile_empty)
        return 0u;
    if (kind == path_tile_full)
        return all_path_samples;

    const ivec4 backdrop = kind == path_tile_variable_winding
        ? ivec4(path_words[first + uint(entry.w) + uint(pixel.y % path_tile_size)])
        : ivec4(int(entry.w));
    ivec4 winding[4] = ivec4[4](ivec4(backdrop.x), ivec4(backdrop.y), ivec4(backdrop.z), ivec4(backdrop.w));
    const uint edge_list = first + uint(entry.y);
    const uint edge_data = first + 1u + uint(size.x * size.y);
    const uint count = uint(entry.z);

    const vec4 offsets = vec4(-0.375, -0.125, 0.125, 0.375);
    const vec4 xs = gl_FragCoord.x + offsets;
    const vec4 ys = gl_FragCoord.y + offsets;
    uvec4 indices = uvec4(0);
    for (uint i = 0u; i < count; ++i) {
        const uint slot = i & 3u;
        if (slot == 0u)
            indices = uvec4(path_words[edge_list + i / 4u]);
        const vec4 edge = path_words[edge_data + indices[slot]];
        const float top = min(edge.y, edge.w);
        const float bottom = max(edge.y, edge.w);
        const int direction = edge.y < edge.w ? 1 : -1;
        for (int row = 0; row < 4; ++row) {
            const float y = ys[row];
            if (top <= y && y < bottom) {
                const float x = mix(edge.x, edge.z, (y - edge.y) / (edge.w - edge.y));
                winding[row] += ivec4(lessThan(xs, vec4(x))) * direction;
            }
        }
    }

    uint mask = 0u;
    for (int row = 0; row < 4; ++row) {
        const ivec4 values = even_odd ? winding[row] & ivec4(1) : winding[row];
        for (int column = 0; column < 4; ++column) {
            if (values[column] != 0)
                mask |= 1u << (row * 4 + column);
        }
    }
    return mask;
}

float path_coverage(uint mask) {
    return float(bitCount(mask)) / 16;
}
