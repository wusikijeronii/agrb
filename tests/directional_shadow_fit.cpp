#include <agrb/directional_shadow_fit.hpp>
#include <stdexcept>

void test_directional_shadow_fit()
{
    const amal::vec3 light{0, 1, 0};
    agrb::directional_shadow_fit fit(light);
    amal::mat4 projection;
    if (fit.projection(projection)) throw std::runtime_error("Empty bounds have no projection");

    amal::mat4 model(1.0f);
    model[3] = {5, -2, 8, 1};
    fit.add_bounds(model, {-3, 0, -1}, {3, 4, 1});
    if (!fit.projection(projection)) throw std::runtime_error("Failed to fit transformed box");
    for (int corner = 0; corner < 8; ++corner)
    {
        const auto p = projection * model * amal::vec4(corner & 1 ? 3 : -3, corner & 2 ? 4 : 0, corner & 4 ? 1 : -1, 1);
        if (std::abs(p.x) > 1 || std::abs(p.y) > 1 || p.z <= 0 || p.z >= 1 || p.w != 1)
            throw std::runtime_error("Caster or receiver is clipped");
    }
    const auto near = projection * amal::vec4(5, 2, 8, 1);
    const auto far = projection * amal::vec4(5, -2, 8, 1);
    if (near.x != far.x || near.y != far.y || near.z >= far.z)
        throw std::runtime_error("Caster closer to the light must win a less-depth test");

    agrb::directional_shadow_fit flat(light);
    flat.add_bounds(model, {-3, 0, -1}, {3, 0, 1});
    if (!flat.projection(projection) || !std::isfinite(projection[3].z))
        throw std::runtime_error("Coplanar casters require a finite depth range");
}

#ifndef PROCESS_UNITTEST
int main() { test_directional_shadow_fit(); }
#endif
