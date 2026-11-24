#ifndef AGRB_NORMAL_OCTAHEDRON_GLSL
#define AGRB_NORMAL_OCTAHEDRON_GLSL

vec2 agrb_fold_octahedron(vec2 p)
{
    vec2 signs = mix(vec2(-1.0), vec2(1.0), greaterThanEqual(p, vec2(0.0)));
    return (1.0 - abs(p.yx)) * signs;
}

// Input is a nonzero world- or view-space direction. Both encoded components are in [-1, 1].
vec2 agrb_encode_octahedral(vec3 n)
{
    vec2 p = n.xy / dot(abs(n), vec3(1.0));
    return n.z < 0.0 ? agrb_fold_octahedron(p) : p;
}

vec3 agrb_decode_octahedral(vec2 p)
{
    vec3 n = vec3(p, 1.0 - abs(p.x) - abs(p.y));
    if (n.z < 0.0) n.xy = agrb_fold_octahedron(n.xy);
    return normalize(n);
}
#endif
