#include <agrb/preview_gi.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
    using vec = amal::vec3;
    const vec receiver{2, 0, 0};
    const vec toward_panel{-1, 0, 0};
    struct scene
    {
        std::vector<agrb::diffuse_vertex> vertices;
        std::vector<agrb::diffuse_triangle> faces;
        void panel(float x, unsigned div, float half_extent, vec normal, vec radiance)
        {
            for (unsigned i = 0; i < div; ++i)
                for (unsigned j = 0; j < div; ++j)
                {
                    const unsigned first = static_cast<unsigned>(vertices.size());
                    for (auto [u, v] : {std::pair{i, j}, {i + 1, j}, {i + 1, j + 1}, {i, j + 1}})
                        vertices.push_back(
                            {{x, half_extent * (2.f * u / div - 1), half_extent * (2.f * v / div - 1)}, normal});
                    faces.push_back({{first, first + 1, first + 2}, vec{0}, radiance});
                    faces.push_back({{first, first + 2, first + 3}, vec{0}, radiance});
                }
        }
        vec bake(agrb::diffuse_gi_quality quality) const
        {
            agrb::preview_gi_grid grid({0, -1.5f, -1.5f}, {3, 1.5f, 1.5f}, 24, quality);
            for (const auto &f : faces)
                grid.add_triangle(vertices[f.vertices[0]], vertices[f.vertices[1]], vertices[f.vertices[2]],
                                  f.reflectance, f.emission_radiance);
            grid.bake({});
            return grid.sample(receiver, toward_panel);
        }
    };

    vec solution(unsigned divisions, bool reverse, bool occlude, vec Le, bool compare_reference = false)
    {
        struct scene scene;
        scene.panel(0, divisions, .5f, reverse ? toward_panel : -toward_panel, Le);
        scene.panel(2, 1, .7f, toward_panel, vec{0});
        if (occlude) scene.panel(1, 1, 1.f, toward_panel, vec{0});
        if (compare_reference)
        {
            scene.vertices.push_back({receiver, toward_panel});
            const vec reference(agrb::bake_diffuse_bounce(scene.vertices, scene.faces, {}, 4096).back());
            const vec measured = scene.bake(agrb::diffuse_gi_quality::fast);
            if (std::abs(reference.x - measured.x) > .025f * reference.x)
                throw std::runtime_error("Surface emission disagrees with the high-sample triangle reference");
            if (scene.bake(agrb::diffuse_gi_quality::preview) != vec{0})
                throw std::runtime_error("Fast emission was applied to Preview GI");
            return measured;
        }
        return scene.bake(agrb::diffuse_gi_quality::fast);
    }
} // namespace

void test_fast_gi_emission()
{
    const vec Le{3.5f, .8f, .2f};
    // Independent projected-solid-angle integral of a unit square two metres away.
    constexpr unsigned n = 256;
    double integral = 0;
    for (unsigned i = 0; i < n; ++i)
        for (unsigned j = 0; j < n; ++j)
        {
            const double y = (i + .5) / n - .5, z = (j + .5) / n - .5, d2 = 4 + y * y + z * z;
            integral += 4. / (d2 * d2 * n * n);
        }
    const vec result = solution(1, false, false, Le, true);
    const vec dense = solution(16, false, false, 2.f * Le);
    for (unsigned i = 0; i < 3; ++i)
    {
        if (std::abs(result[i] - integral * Le[i]) > .025 * integral * Le[i])
            throw std::runtime_error("Emission radiance has incorrect units or color");
        if (std::abs(dense[i] - 2.f * result[i]) > .005f * result[i])
            throw std::runtime_error("Emitted power changed with homogeneous tessellation or radiance scaling");
    }
    if (solution(1, true, false, Le) != vec{0} || solution(1, false, true, Le) != vec{0})
        throw std::runtime_error("Emissive transport leaked through an opaque sheet or its emitting back face");
}

#ifndef PROCESS_UNITTEST
int main()
{
    try
    {
        test_fast_gi_emission();
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#endif
