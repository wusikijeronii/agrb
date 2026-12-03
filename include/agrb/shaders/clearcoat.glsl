#ifndef AGRB_CLEARCOAT_GLSL
#define AGRB_CLEARCOAT_GLSL
#include "metallic_roughness.glsl"

// Fresnel layer for a dielectric interface with IOR 1.5.
float agrb_coat_fraction(float nv, float weight)
{
    return clamp(weight, 0.0, 1.0) * (0.04 + 0.96 * pow(1.0 - clamp(nv, 0.0, 1.0), 5.0));
}

float agrb_coat_brdf(vec3 n, vec3 v, vec3 l, float roughness)
{
    float nl = dot(n, l), nv = dot(n, v);
    if (nl <= 0.0 || nv <= 0.0) return 0.0;
    float nh = clamp(dot(n, normalize(v+l)), 0.0, 1.0);
    return agrb_ggx_lobe(nh, nv, nl, roughness);
}
#endif
