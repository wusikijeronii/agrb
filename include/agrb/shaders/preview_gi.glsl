#ifndef AGRB_PREVIEW_GI_GLSL
#define AGRB_PREVIEW_GI_GLSL

// Define AGRB_PREVIEW_LOAD(i) as a vec4 read from the application's probe buffer.
int agrb_preview_cell(ivec3 p, ivec3 dims) { return (p.z * dims.y + p.y) * dims.x + p.x; }

bool agrb_preview_visible(vec3 start, ivec3 goal, ivec3 dims, int base)
{
    ivec3 current = ivec3(floor(start)), step_dir = sign(goal - current);
    vec3 delta = vec3(goal) + 0.5 - start;
    vec3 edge = vec3(current + max(step_dir, ivec3(0)));
    vec3 next = vec3(1e20), increment = vec3(1e20);
    for (int axis = 0; axis < 3; ++axis)
        if (step_dir[axis] != 0)
        {
            next[axis] = (edge[axis] - start[axis]) / delta[axis];
            increment[axis] = 1.0 / abs(delta[axis]);
        }
    // Lookup is offset 0.65 cells and each trilinear corner is at most two cells away per axis.
    for (int i = 0; i < 6; ++i)
    {
        if (all(equal(current, goal))) return true;
        int axis = next.x <= next.y && next.x <= next.z ? 0 : (next.y <= next.z ? 1 : 2);
        current[axis] += step_dir[axis];
        if (all(equal(current, goal))) return true;
        if (AGRB_PREVIEW_LOAD(base + 6 * agrb_preview_cell(current, dims)).w != 0.0) return false;
        next[axis] += increment[axis];
    }
    return false;
}

vec3 agrb_preview_irradiance(vec3 position_m, vec3 geometric_normal, vec3 shading_normal, vec3 origin_m, float cell_size, ivec3 dims, int base)
{
    vec3 p = (position_m - origin_m) / cell_size;
    if (any(lessThan(p, vec3(0))) || any(greaterThanEqual(p, vec3(dims))) ||
        !(dot(geometric_normal, geometric_normal) > 0.0) || !(dot(shading_normal, shading_normal) > 0.0))
        return vec3(0);
    vec3 side = normalize(geometric_normal), n = normalize(shading_normal);
    bool surface = AGRB_PREVIEW_LOAD(base + 6 * agrb_preview_cell(ivec3(p), dims)).w >= 2.0;
    vec3 lookup = p + side * (surface ? 0.0 : 0.65) - 0.5, f = fract(lookup);
    vec3 result = vec3(0);
    float total = 0.0;
    for (int i = 0; i < 8; ++i)
    {
        ivec3 offset = ivec3(i & 1, (i >> 1) & 1, i >> 2), q = ivec3(floor(lookup)) + offset;
        if (any(lessThan(q, ivec3(0))) || any(greaterThanEqual(q, dims))) continue;
        int slot = base + 6 * agrb_preview_cell(q, dims);
        float back = AGRB_PREVIEW_LOAD(slot).w, support = 1.0;
        if (back >= 2.0)
        {
            vec3 plane = vec3(AGRB_PREVIEW_LOAD(slot+1).w, AGRB_PREVIEW_LOAD(slot+2).w, AGRB_PREVIEW_LOAD(slot+3).w);
            float alignment = dot(side, plane);
            bool front = surface ? alignment >= 0.0 : dot(plane, p) >= AGRB_PREVIEW_LOAD(slot+4).w;
            if (surface) support = abs(alignment);
            if (!front) slot = base + int(back) - 2;
        }
        else if (back != 0.0) continue;
        else if (surface) support = clamp(4.0 * dot(side, vec3(q) + 0.5 - p), 0.0, 1.0);
        if (!surface && !agrb_preview_visible(p, q, dims, base)) continue;
        vec3 weights = mix(1.0 - f, f, vec3(offset));
        float w = support * weights.x * weights.y * weights.z;
        for (int k = 0; k < 3; ++k)
            result += AGRB_PREVIEW_LOAD(slot + 2*k + int(n[k] < 0.0)).rgb * (w*n[k]*n[k]);
        total += w;
    }
    return total > 0.0 ? result / total : vec3(0);
}

vec3 agrb_preview_irradiance(vec3 position_m, vec3 normal, vec3 origin_m, float cell_size, ivec3 dims, int base)
{
    return agrb_preview_irradiance(position_m, normal, normal, origin_m, cell_size, dims, base);
}

#endif
