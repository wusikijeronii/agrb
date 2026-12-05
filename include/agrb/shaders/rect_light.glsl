#ifndef AGRB_RECT_LIGHT_GLSL
#define AGRB_RECT_LIGHT_GLSL

// GGX fit from Heitz, Dupuy, Hill and Neubelt, SIGGRAPH 2016.
// Integrate the projected, horizon-clipped emitter polygon in the LTC basis.
float agrb_ltc_integral(mat3 transform, vec3 corners[4])
{
    vec3 clipped[5];
    int count = 0;
    vec3 previous = transform * corners[3];
    for (int i = 0; i < 4; ++i)
    {
        vec3 current = transform * corners[i];
        if ((current.z > 0.0) != (previous.z > 0.0))
            clipped[count++] = mix(previous, current, previous.z / (previous.z - current.z));
        if (current.z > 0.0) clipped[count++] = current;
        previous = current;
    }
    if (count < 3) return 0.0;
    float sum = 0.0;
    previous = normalize(clipped[count - 1]);
    for (int i = 0; i < count; ++i)
    {
        vec3 current = normalize(clipped[i]);
        vec3 edge = cross(previous, current);
        float sine = length(edge);
        if (sine > 0.0) sum += edge.z * atan(sine, dot(previous, current)) / sine;
        previous = current;
    }
    return clamp(abs(sum) * 0.15915494309, 0.0, 1.0);
}

// offset = center minus shading point; cross(u,w) points out of the emitting side.
vec3 agrb_rect_ggx(vec3 n, vec3 v, vec3 offset, vec3 u, vec3 w, vec3 base, float metal, float roughness,
                   sampler2D matrix_lut, sampler2D amplitude_lut, float dielectric_f0)
{
    if (dot(cross(u, w), offset) >= 0.0) return vec3(0.0);
    float nv = dot(n, v);
    if (nv <= 0.0) return vec3(0.0);
    vec3 tangent = v - n * nv;
    if (dot(tangent, tangent) < 1e-8)
        tangent = cross(abs(n.z) < 0.9 ? vec3(0, 0, 1) : vec3(0, 1, 0), n);
    tangent = normalize(tangent);
    mat3 to_local = transpose(mat3(tangent, cross(n, tangent), n));
    vec3 corners[4] = vec3[4](offset - u - w, offset + u - w, offset + u + w, offset - u + w);
    if (dot(n, offset) + abs(dot(n, u)) + abs(dot(n, w)) <= 0.0) return vec3(0.0);
    vec2 uv = (vec2(roughness, sqrt(1.0 - clamp(nv, 0.0, 1.0))) * 63.0 + 0.5) / 64.0;
    vec4 m = texture(matrix_lut, uv);
    vec2 amplitude = texture(amplitude_lut, uv).rg;
    mat3 inverse_ltc = mat3(vec3(m.x, 0, m.y), vec3(0, 1, 0), vec3(m.z, 0, m.w));
    vec3 f0 = mix(vec3(dielectric_f0), base, metal);
    float diffuse = agrb_ltc_integral(to_local, corners);
    float specular = agrb_ltc_integral(inverse_ltc * to_local, corners);
    return base * (1.0 - metal) * (1.0 - f0) * diffuse +
           (f0 * amplitude.x + (1.0 - f0) * amplitude.y) * specular;
}
vec3 agrb_rect_ggx(vec3 n, vec3 v, vec3 offset, vec3 u, vec3 w, vec3 base, float metal, float roughness,
                   sampler2D matrix_lut, sampler2D amplitude_lut)
{
    return agrb_rect_ggx(n,v,offset,u,w,base,metal,roughness,matrix_lut,amplitude_lut,0.04);
}
#endif
