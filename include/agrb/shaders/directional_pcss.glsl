#ifndef AGRB_DIRECTIONAL_PCSS_GLSL
#define AGRB_DIRECTIONAL_PCSS_GLSL

// Vogel disk samples shared by the blocker search and the visibility filter.
const vec2 agrb_shadow_disk[32] = vec2[](
    vec2(0.125000, 0.000000), vec2(-0.159645, 0.146248), vec2(0.024436, -0.278438),
    vec2(0.201222, 0.262459), vec2(-0.369268, -0.065318), vec2(0.349802, -0.222516),
    vec2(-0.117002, 0.435242), vec2(-0.223136, -0.429634), vec2(0.484115, 0.176798),
    vec2(-0.503641, 0.207896), vec2(0.242788, -0.518824), vec2(0.179414, 0.572001),
    vec2(-0.540757, -0.313380), vec2(0.634370, -0.139464), vec2(-0.387146, 0.550675),
    vec2(-0.089440, -0.690200), vec2(0.549072, 0.462758), vec2(-0.738878, 0.030555),
    vec2(0.538955, -0.536332), vec2(-0.036058, 0.779792), vec2(-0.512818, -0.614527),
    vec2(0.812360, 0.109302), vec2(-0.688311, 0.478909), vec2(0.188086, -0.836061),
    vec2(0.435033, 0.759191), vec2(-0.850448, -0.271316), vec2(0.826102, -0.381680),
    vec2(-0.357888, 0.855156), vec2(-0.319407, -0.888034), vec2(0.849909, 0.446688),
    vec2(-0.944035, 0.248845), vec2(0.536596, -0.834530)
);

// Compare at the actual texel center, correcting depth variation across a planar receiver.
float agrb_shadow_gap(sampler2D depths, vec2 uv, float receiver, vec4 plane, vec2 offset, vec2 dimensions, vec3 tile)
{
    vec2 tap = uv + offset;
    if (any(lessThan(tap, vec2(0))) || any(greaterThanEqual(tap, vec2(1)))) return 0.0;
    ivec2 texel = ivec2(floor(tap * dimensions));
    vec2 actual_offset = (vec2(texel) + 0.5) / dimensions - uv;
    float receiver_depth = clamp(receiver + dot(plane.xy, actual_offset) - dot(plane.zw, abs(actual_offset)), 0.0, 1.0);
    return max(receiver_depth - texelFetch(depths, texel + ivec2(tile.xy * dimensions), 0).r, 0.0);
}

// Blend four binary tests within the actual texel footprint. Gather returns
// (x0,y1), (x1,y1), (x1,y0), (x0,y0); correct each receiver depth at its own texel center.
float agrb_shadow_coverage(sampler2D depths, vec2 uv, float receiver, vec4 plane, vec2 offset, vec2 dimensions, vec3 tile)
{
    vec2 tap = uv + offset;
    if (any(lessThan(tap, -0.5 / dimensions)) || any(greaterThan(tap, 1.0 + 0.5 / dimensions))) return 1.0;
    // Keep the entire 2x2 gather inside this cascade.
    if (tile.z < 1.0 && any(greaterThan(abs(tap - 0.5), 0.5 - 0.5 / dimensions))) return 1.0;
    vec2 fraction = fract(tap * dimensions - 0.5);
    vec2 low = offset - fraction / dimensions;
    vec2 high = low + 1.0 / dimensions;
    vec4 dx = vec4(low.x, high.x, high.x, low.x);
    vec4 dy = vec4(high.y, high.y, low.y, low.y);
    vec4 reference = clamp(receiver + plane.x * dx + plane.y * dy - plane.z * abs(dx) - plane.w * abs(dy), 0.0, 1.0);
    vec4 visibility = vec4(lessThanEqual(reference, textureGather(depths, (tile.xy + tap) * tile.z, 0)));
    return mix(mix(visibility.w, visibility.z, fraction.x), mix(visibility.x, visibility.y, fraction.x), fraction.y);
}

// Average visibility along the long axis of a projected screen pixel.
// On magnified maps use a small tent instead of a single binary comparison.
float agrb_shadow_pixel(sampler2D depths, vec2 uv, float receiver, vec4 plane, vec2 dimensions, vec3 tile, vec2 axis)
{
    float width = length(axis * dimensions);
    if (width > 1.5)
    {
        int count = clamp(int(ceil(width)), 4, 12);
        float sum = 0.0;
        for (int i = 0; i < count; ++i)
        {
            float t = (float(i) + 0.5) / float(count) - 0.5;
            sum += agrb_shadow_coverage(depths, uv, receiver, plane, t * axis, dimensions, tile);
        }
        return sum / float(count);
    }
    vec2 d = 0.30 / dimensions;
    float sum = agrb_shadow_coverage(depths, uv, receiver, plane, d, dimensions, tile)
              + agrb_shadow_coverage(depths, uv, receiver, plane, -d, dimensions, tile)
              + agrb_shadow_coverage(depths, uv, receiver, plane, vec2(d.x, -d.y), dimensions, tile)
              + agrb_shadow_coverage(depths, uv, receiver, plane, vec2(-d.x, d.y), dimensions, tile);
    return sum * 0.25;
}

// Orthographic PCSS. For an angular disk source, penumbra radius in scene units is
// blocker-receiver distance * tan(angular radius). radius_per_depth converts that
// distance from normalized shadow depth to UV along each fitted orthographic axis.
// tile.xy is the integer tile coordinate, tile.z the fraction of the atlas edge.
float agrb_directional_pcss(sampler2D depths, vec2 uv, float receiver, vec2 slope, vec2 radius_per_depth, vec2 slope_error, vec3 tile, vec2 axis)
{
    vec4 plane = vec4(slope, slope_error);
    vec2 dimensions = vec2(textureSize(depths, 0)) * tile.z;
    vec2 search_radius = min(receiver * radius_per_depth, vec2(1));
    if (max(search_radius.x * dimensions.x, search_radius.y * dimensions.y) < 0.5)
        return agrb_shadow_pixel(depths, uv, receiver, plane, dimensions, tile, axis);

    float center_gap = agrb_shadow_gap(depths, uv, receiver, plane, vec2(0), dimensions, tile);
    float gap_sum = center_gap;
    int blockers = center_gap > 0.0 ? 1 : 0;
    for (int i = 0; i < 32; i += 2)
    {
        float gap = agrb_shadow_gap(depths, uv, receiver, plane, search_radius * agrb_shadow_disk[i], dimensions, tile);
        gap_sum += gap;
        blockers += gap > 0.0 ? 1 : 0;
    }
    vec2 penumbra = radius_per_depth * (gap_sum / float(max(1, blockers)));
    if (max(penumbra.x * dimensions.x, penumbra.y * dimensions.y) < 0.5)
        return agrb_shadow_pixel(depths, uv, receiver, plane, dimensions, tile, axis);

    float visible = 0.0;
    for (int i = 0; i < 32; ++i)
    {
        // Permute the strata to avoid coupling the pixel offset to disk radius.
        float t = (float((i * 13) % 32) + 0.5) / 32.0 - 0.5;
        vec2 offset = penumbra * agrb_shadow_disk[i] + axis * t;
        visible += agrb_shadow_coverage(depths, uv, receiver, plane, offset, dimensions, tile);
    }
    return visible / 32.0;
}

float agrb_directional_pcss(sampler2D depths, vec2 uv, float receiver, vec2 slope, vec2 radius_per_depth, vec2 slope_error, vec3 tile)
{
    return agrb_directional_pcss(depths, uv, receiver, slope, radius_per_depth, slope_error, tile, vec2(0));
}

float agrb_directional_pcss(sampler2D depths, vec2 uv, float receiver, vec2 slope, vec2 radius_per_depth, vec2 slope_error)
{
    return agrb_directional_pcss(depths, uv, receiver, slope, radius_per_depth, slope_error, vec3(0,0,1));
}

float agrb_directional_pcss(sampler2D depths, vec2 uv, float receiver, vec2 slope, vec2 radius_per_depth)
{
    return agrb_directional_pcss(depths, uv, receiver, slope, radius_per_depth, vec2(0));
}

#endif
