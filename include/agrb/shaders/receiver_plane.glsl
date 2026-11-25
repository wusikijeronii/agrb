#ifndef AGRB_RECEIVER_PLANE_GLSL
#define AGRB_RECEIVER_PLANE_GLSL

#ifdef STAGE_FRAGMENT
// Evaluate on the rasterized primitive before any discard or divergent material/light branch.
vec3 agrb_raster_plane(vec3 world_position)
{
    return cross(dFdxFine(world_position), dFdyFine(world_position));
}
#endif

// Map the unoriented plane's upper octahedral hemisphere to a square. The three
// coordinate axes are exact. All 175x175 codes are positive normalized binary16
// (0x0400..0x7ba0); zero remains the empty pixel.
float agrb_pack_receiver_plane(vec3 plane)
{
    float norm = dot(abs(plane), vec3(1));
    if (!(norm > 0.0) || isinf(norm)) return unpackHalf2x16(0x7ba1u).x;
    vec2 p = plane.xy * (plane.z < 0.0 ? -1.0 : 1.0) / norm;
    uvec2 cell = uvec2(round(clamp(vec2(p.x + p.y, p.x - p.y), -1.0, 1.0) * 87.0) + 87.0);
    return unpackHalf2x16(0x0400u + cell.x + 175u * cell.y).x;
}

vec3 agrb_unpack_receiver_plane(float code)
{
    uint bits = packHalf2x16(vec2(code, 0.0)) & 0xffffu;
    if (bits < 0x0400u || bits > 0x7ba0u) return vec3(0);
    uint cell = bits - 0x0400u;
    vec2 ab = (vec2(cell % 175u, cell / 175u) - 87.0) / 87.0;
    return normalize(vec3(0.5 * (ab.x + ab.y), 0.5 * (ab.x - ab.y), 1.0 - max(abs(ab.x), abs(ab.y))));
}

// A half cell changes the unnormalized octahedral vector by at most sqrt(2)/174.
// Its length is >=1/sqrt(3), hence angular error is below 0.015 radians.
const float agrb_receiver_plane_error = 0.015;

#endif
