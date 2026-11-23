#ifndef AGRB_PHOTOMETRY_GLSL
#define AGRB_PHOTOMETRY_GLSL

// A grid header consists of the payload word offset, vertical count and horizontal count.
// Payload stores float32 degree knots then float32 candela in horizontal-major order.
layout(std430, set = AGRB_PHOTOMETRY_SET, binding = AGRB_PHOTOMETRY_BINDING) readonly buffer AgrbPhotometry
{
    uint words[];
} agrb_ies;

float agrb_ies_value(uint i) { return uintBitsToFloat(agrb_ies.words[i]); }

uint agrb_ies_interval(uint start, uint count, float angle)
{
    uint lo = 0u, hi = count - 1u;
    while (lo + 1u < hi)
    {
        uint mid = (hi + lo) / 2u;
        if (agrb_ies_value(start + mid) <= angle) lo = mid;
        else hi = mid;
    }
    return lo;
}

float agrb_ies_fraction(uint i, float angle)
{
    float a = agrb_ies_value(i), b = agrb_ies_value(i + 1u);
    return clamp((angle - a) / (b - a), 0.0, 1.0);
}

float agrb_ies_candela(uint profile, vec3 nadir, vec3 c0, vec3 light_to_surface)
{
    uint header = profile * 3u;
    uint vert = agrb_ies.words[header];
    uint nv = agrb_ies.words[header + 1u], nh = agrb_ies.words[header + 2u];
    if (nv < 2u || nh == 0u) return 0.0;
    uint horiz = vert + nv, samples = horiz + nh;
    float theta = degrees(acos(clamp(dot(nadir, light_to_surface), -1.0, 1.0)));
    if (theta < agrb_ies_value(vert) || theta > agrb_ies_value(horiz - 1u)) return 0.0;
    uint v = agrb_ies_interval(vert, nv, theta);
    float t = agrb_ies_fraction(vert + v, theta);
    if (nh == 1u) return mix(agrb_ies_value(samples + v), agrb_ies_value(samples + v + 1u), t);
    float x = dot(light_to_surface, c0), y = dot(light_to_surface, cross(-nadir, c0));
    float phi = abs(x) + abs(y) < 1e-7 ? 0.0 : mod(degrees(atan(y, x)) + 360.0, 360.0);
    float extent = agrb_ies_value(samples - 1u);
    if (extent <= 180.0) phi = min(phi, 360.0 - phi);
    if (extent == 90.0) phi = min(phi, 180.0 - phi);
    uint h = agrb_ies_interval(horiz, nh, phi);
    uint i = samples + h * nv + v;
    float a = mix(agrb_ies_value(i), agrb_ies_value(i + 1u), t);
    float b = mix(agrb_ies_value(i + nv), agrb_ies_value(i + nv + 1u), t);
    return mix(a, b, agrb_ies_fraction(horiz + h, phi));
}
#endif
