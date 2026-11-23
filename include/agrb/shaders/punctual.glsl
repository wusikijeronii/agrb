#ifndef AGRB_PUNCTUAL_GLSL
#define AGRB_PUNCTUAL_GLSL

// Peak candela divided by squared distance in metres gives normal-incidence lux.
float agrb_point_illuminance(float candela, float distance_squared_metres)
{
    return max(candela, 0.0) / max(distance_squared_metres, 1e-8);
}

// Both forward and light_to_surface are unit vectors directed away from the emitter.
float agrb_spot_attenuation(vec3 forward, vec3 light_to_surface, float inner_cos, float outer_cos)
{
    float cosine = dot(forward, light_to_surface);
    if (inner_cos <= outer_cos) return step(outer_cos, cosine);
    float t = clamp((cosine - outer_cos) / (inner_cos - outer_cos), 0.0, 1.0);
    return t * t;
}

#endif
