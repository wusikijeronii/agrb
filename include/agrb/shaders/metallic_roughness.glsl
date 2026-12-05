#ifndef AGRB_METALLIC_ROUGHNESS_GLSL
#define AGRB_METALLIC_ROUGHNESS_GLSL

float agrb_ggx_lobe(float nh, float nv, float nl, float roughness)
{
    const float pi = 3.14159265359;
    float alpha = max(roughness * roughness, 0.002);
    float a2 = alpha * alpha;
    // Equivalent to nh^2 * (a2 - 1) + 1, preserving precision for smooth surfaces.
    float d = (1.0 - nh) * (1.0 + nh) + nh * nh * a2;
    float distribution = a2 / (pi * d * d);
    float smith_v = nl * sqrt(a2 + (1.0 - a2) * nv * nv);
    float smith_l = nv * sqrt(a2 + (1.0 - a2) * nl * nl);
    return distribution * (0.5 / max(smith_v + smith_l, 1e-7));

}

// Radiance per unit incident irradiance. n, v and l are unit vectors directed
// away from the surface; inputs and result are in a linear RGB color space.
vec3 agrb_metallic_roughness_brdf(vec3 n, vec3 v, vec3 l, vec3 base_color, float metallic, float roughness, float dielectric_f0)
{
    const float pi = 3.14159265359;
    float nl = dot(n, l);
    float nv = dot(n, v);
    if (nl <= 0.0 || nv <= 0.0) return vec3(0.0);
    vec3 h = normalize(v + l);
    float nh = clamp(dot(n, h), 0.0, 1.0);
    float vh = clamp(dot(v, h), 0.0, 1.0);

    float specular_lobe = agrb_ggx_lobe(nh, nv, nl, roughness);

    vec3 f0 = mix(vec3(dielectric_f0), base_color, metallic);
    vec3 fresnel = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    vec3 diffuse = (1.0 - metallic) * (1.0 - fresnel) * base_color / pi;
    return diffuse + specular_lobe * fresnel;
}

vec3 agrb_metallic_roughness_brdf(vec3 n, vec3 v, vec3 l, vec3 base_color, float metallic, float roughness)
{
    return agrb_metallic_roughness_brdf(n,v,l,base_color,metallic,roughness,0.04);
}
#endif
