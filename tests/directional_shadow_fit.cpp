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

    amal::mat4 tile, moved;
    constexpr float pitch = 4.f / 1024;
    if (fit.cascade(tile, {}, 0, 1024) || fit.cascade(tile, {}, 2, 0) ||
        agrb::directional_shadow_fit(light).cascade(tile, {}, 2, 1024))
        throw std::runtime_error("Invalid cascade fit accepted");
    if (!fit.cascade(tile, {}, 2, 1024) || !fit.cascade(moved, {pitch * 0.25f, 0, 0}, 2, 1024) ||
        tile[3].x != moved[3].x || tile[3].y != moved[3].y)
        throw std::runtime_error("Sub-texel camera motion shifted the cascade");
    if (!fit.cascade(moved, {pitch, 0, 0}, 2, 1024) ||
        std::abs(moved[3].x) + std::abs(moved[3].y) != 2.f / 1024)
        throw std::runtime_error("Cascade did not follow one texel of camera motion");
    for (int i = 0; i < 4; ++i)
        if (tile[i].z != projection[i].z) throw std::runtime_error("Cascade lost scene depth");

    agrb::directional_shadow_fit::light_bounds boxes[] = {
        fit.add_bounds(model, {-1, -100, -1}, {1, 100, 1}),
        fit.add_bounds(amal::mat4(1.f), {-1, 0, -1}, {1, 90, 1})};
    if (fit.cascade(moved, {}, 2, 1024, {boxes, 1}))
        throw std::runtime_error("Distant geometry expanded tile depth");
    if (!fit.cascade(moved, {}, 2, 1024, boxes) || (moved * amal::vec4(0, 90, 0, 1)).z <= 0 ||
        (moved * amal::vec4(0, 0, 0, 1)).z >= 1 || (moved * amal::vec4(0, 100, 0, 1)).z >= 0)
        throw std::runtime_error("Incorrect caster depth in tile");

    agrb::directional_shadow_fit flat(light);
    flat.add_bounds(model, {-3, 0, -1}, {3, 0, 1});
    if (!flat.projection(projection) || !std::isfinite(projection[3].z))
        throw std::runtime_error("Coplanar casters require a finite depth range");
}

#ifndef PROCESS_UNITTEST
int main() { test_directional_shadow_fit(); }
#endif
