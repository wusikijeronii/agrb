#ifndef AGRB_SHEEN_GLSL
#define AGRB_SHEEN_GLSL

vec4 agrb_sheen_moment(sampler2D table, float cosine, float roughness, float section)
{
    vec2 t = vec2(sqrt(clamp(cosine,0.0,1.0)),clamp(roughness,0.0,1.0));
    return textureLod(table,(vec2(32.0*section+0.5,0.5)+31.0*t)/vec2(96,32),0.0);
}

float agrb_sheen_brdf(float nv, float nl, float nh, float roughness, float projected_v, float projected_l)
{
    if (nv <= 0.0 || nl <= 0.0) return 0.0;
    float inv_alpha = 1.0/max(roughness*roughness,0.01);
    float distribution = (2.0 + inv_alpha)*pow(max(0.0,(1.0-nh)*(1.0+nh)),0.5*inv_alpha)/6.28318530718;
    // Height-correlated Smith visibility from projected areas of the same Charlie NDF.
    return distribution/(4.0*max(nl*projected_v + nv*projected_l - nv*nl,1e-7));
}

vec3 agrb_sheen_layer(vec3 base, vec3 n, vec3 v, vec3 l, vec4 sheen, vec2 view_terms, sampler2D table)
{
    float nv=dot(n,v), nl=dot(n,l);
    if (nv<=0.0 || nl<=0.0) return vec3(0);
    vec2 light_terms=agrb_sheen_moment(table,nl,sheen.a,0).xy;
    float strength=max(sheen.r,max(sheen.g,sheen.b));
    float attenuation=clamp(1.0-strength*max(view_terms.x,light_terms.x),0.0,1.0);
    float nh=clamp(dot(n,normalize(v+l)),0.0,1.0);
    return base*attenuation + sheen.rgb*agrb_sheen_brdf(nv,nl,nh,sheen.a,view_terms.y,light_terms.y);
}
#endif
