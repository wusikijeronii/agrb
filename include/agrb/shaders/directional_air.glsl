#ifndef AGRB_DIRECTIONAL_AIR_GLSL
#define AGRB_DIRECTIONAL_AIR_GLSL

// Homogeneous single scattering; world_to_shadow is an orthographic directional projection.
vec3 agrb_directional_air(vec3 surface, vec3 origin, vec3 end_world, vec3 ray_world,
                          float optical_depth, vec3 direction_to_light, vec3 illuminance,
                          mat4 world_to_shadow, sampler2DShadow depth_map, bool has_casters, float depth_bias, float tile_scale)
{
    float transmission = exp(-optical_depth);
    float scatter = 1.0 - transmission;
    if (has_casters)
    {
        vec3 start = (world_to_shadow * vec4(origin, 1.0)).xyz;
        vec3 delta = mat3(world_to_shadow) * (end_world - origin);
        // The shadow extends behind the last caster. Only XY and the near plane bound the rays.
        vec3 lower = vec3(-1,-1,0), upper = vec3(1,1,1e20);
        float enter = 0.0, leave = 1.0;
        for (int axis=0; axis<3; ++axis)
        {
            if (abs(delta[axis]) < 1e-12)
            {
                if (start[axis]<lower[axis] || start[axis]>upper[axis]) leave = -1.0;
            }
            else
            {
                float a=(lower[axis]-start[axis])/delta[axis], b=(upper[axis]-start[axis])/delta[axis];
                enter=max(enter,min(a,b));
                leave=min(leave,max(a,b));
            }
        }
        if (leave>enter)
        {
            const int steps = 32;
            float dt = (leave-enter)/float(steps);
            vec3 step_shadow = delta*dt;
            vec3 shadow = start+delta*(enter+0.5*dt);
            float decay = exp(-optical_depth*dt);
            float weight = exp(-optical_depth*enter)*(1.0-decay);
            for (int i=0;i<steps;++i)
            {
                vec2 uv = (shadow.xy * 0.5 + 0.5) * tile_scale;
                if (tile_scale < 1.0)
                {
                    vec2 inset = 0.5 / vec2(textureSize(depth_map, 0));
                    uv = clamp(uv, inset, tile_scale - inset);
                }
                float visibility = textureLod(depth_map,vec3(uv,min(1.0,shadow.z)-depth_bias),0.0);
                scatter -= weight*(1.0-visibility);
                shadow += step_shadow;
                weight *= decay;
            }
        }
    }
    // Aerosol Henyey-Greenstein phase and single-scattering albedo.
    const float g = 0.55, albedo = 0.9;
    float cosine = clamp(dot(direction_to_light,ray_world),-1.0,1.0);
    float phase = (1.0-g*g)/(12.56637061*pow(1.0+g*g-2.0*g*cosine,1.5));
    return surface*transmission + illuminance*(max(0.0,scatter)*albedo*phase);
}

vec3 agrb_directional_air(vec3 surface, vec3 origin, vec3 end_world, vec3 ray_world,
                          float optical_depth, vec3 direction_to_light, vec3 illuminance,
                          mat4 world_to_shadow, sampler2DShadow depth_map, bool has_casters, float depth_bias)
{
    return agrb_directional_air(surface, origin, end_world, ray_world, optical_depth, direction_to_light,
                                illuminance, world_to_shadow, depth_map, has_casters, depth_bias, 1.0);
}
#endif
