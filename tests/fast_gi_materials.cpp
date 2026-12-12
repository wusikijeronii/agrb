#include <agrb/preview_gi.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
    using vec = amal::vec3;
    struct material
    {
        vec rho, Le;
    };
    constexpr std::uint64_t first_id = 0, second_id = 0xffffffffffffffffULL;
    agrb::preview_gi_grid scene(material a, material b, bool tracked)
    {
        agrb::preview_gi_grid grid({0, -1.5f, -1.5f}, {3, 1.5f, 1.5f}, 16, agrb::diffuse_gi_quality::fast);
        auto rectangle = [&](float x, float ymin, float ymax, float zmin, float zmax, material mat, std::uint64_t id) {
            const agrb::diffuse_vertex p{{x, ymin, zmin}, {1, 0, 0}}, q{{x, ymax, zmin}, {1, 0, 0}},
                r{{x, ymax, zmax}, {1, 0, 0}}, s{{x, ymin, zmax}, {1, 0, 0}};
            for (const auto &t : {std::array{p, q, r}, std::array{p, r, s}})
            {
                if (tracked) grid.add_triangle(t[0], t[1], t[2], mat.rho, mat.Le, id);
                else grid.add_triangle(t[0], t[1], t[2], mat.rho, mat.Le);
            }
        };
        // Both materials share one orientation bin; their clipped areas are in a 3:1 ratio.
        rectangle(0, -.06f, .03f, -.06f, .06f, a, first_id);
        rectangle(0, .03f, .06f, -.06f, .06f, b, second_id);
        // Activating the first material also selects a previously dark donor elsewhere.
        rectangle(0, .3f, .7f, -.2f, .2f, a, first_id);
        rectangle(.75f, .1f, .6f, -.4f, .4f, {vec{0}, vec{0}}, 3);
        return grid;
    }
} // namespace
void test_fast_gi_materials()
{
    const material black{vec{0}, vec{0}}, red{vec{.8f, 0, 0}, vec{0}}, blue{vec{0, 0, .8f}, vec{0}}, glow{vec{0}, vec{.2f, 2.f, .1f}};
    const agrb::diffuse_light source{{.5f, 0, 0}, vec{1}, false};
    const std::span lights(&source, 1);
    auto grid = scene(black, red, true);
    using stage = agrb::diffuse_bake_stage;
    std::vector<stage> stages;
    stages.reserve(2);
    auto observe = [](stage current, void *context) noexcept { static_cast<std::vector<stage> *>(context)->push_back(current); };
    grid.bake(lights, observe, &stages);
    if (stages != std::vector{stage::building_bvh, stage::indirect_lighting})
        throw std::runtime_error("Missing initial bake stages");
    const vec receiver{2, 0, 0}, normal{-1, 0, 0};
    const auto first = grid.sample(receiver, normal);
    if (!(first.x > 0 && first.z == 0)) throw std::runtime_error("Missing initial red illumination");
    auto check = [&](material a, material b, std::span<const agrb::diffuse_light> L) {
        grid.set_material(first_id, a.rho, a.Le);
        grid.set_material(second_id, b.rho, b.Le);
        stages.clear();
        grid.bake(L, observe, &stages);
        if (stages != std::vector{stage::indirect_lighting}) throw std::runtime_error("Spurious BVH progress");
        auto cold = scene(a, b, false);
        cold.bake(L);
        if (grid.visibility_build_count() != 1 || grid.data().size() != cold.data().size())
            throw std::runtime_error("Palette edit rebuilt geometry or changed the field layout");
        for (size_t i = 0; i < grid.data().size(); ++i)
            for (int k = 0; k < 4; ++k)
            {
                const float x = grid.data()[i][k], y = cold.data()[i][k];
                if (std::abs(x - y) > 2e-6f * std::max(1.f, std::abs(y)))
                    throw std::runtime_error("Hot material field differs from a full triangle reconstruction");
            }
    };
    check(blue, glow, lights);
    const auto edited = grid.sample(receiver, normal);
    if (!(edited.y > 0 && edited.z > 0)) throw std::runtime_error("A material sharing a voxel lost its contribution");
    check(glow, black, {});
    check(black, red, lights);
    if (grid.set_material(first_id, black.rho, black.Le) || grid.set_material(97, glow.rho, glow.Le))
        throw std::runtime_error("Identical or unregistered material reported a change");
}
#ifndef PROCESS_UNITTEST
int main()
{
    try
    {
        test_fast_gi_materials();
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#endif
