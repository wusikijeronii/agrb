#include <agrb/preview_gi.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
    using V = amal::vec3;
    struct Aperture
    {
        std::vector<agrb::diffuse_vertex> vertices;
        std::vector<agrb::diffuse_triangle> triangles;

        void rectangle(float x, float y0, float y1, float z0, float z1, V rho)
        {
            const auto n = static_cast<unsigned>(vertices.size());
            for (auto p : {V{x, y0, z0}, V{x, y1, z0}, V{x, y1, z1}, V{x, y0, z1}}) vertices.push_back({p, {1, 0, 0}});
            triangles.push_back({{n, n + 1, n + 2}, rho});
            triangles.push_back({{n, n + 2, n + 3}, rho});
        }

        agrb::preview_gi_grid grid(agrb::diffuse_gi_quality quality) const
        {
            // Same resolution deliberately isolates triangle visibility from grid resolution.
            agrb::preview_gi_grid g({0, -1.5f, -1.5f}, {3, 1.5f, 1.5f}, 16, quality);
            for (const auto &t : triangles)
                g.add_triangle(vertices[t.vertices[0]], vertices[t.vertices[1]], vertices[t.vertices[2]],
                               t.reflectance);
            return g;
        }
    };
} // namespace

void test_fast_gi()
{
    Aperture scene;
    scene.rectangle(0, -.045f, .045f, -.045f, .045f, V{.8f, 0, 0});
    scene.rectangle(1, -1, -.055f, -1, 1, V{0});
    scene.rectangle(1, .055f, 1, -1, 1, V{0});
    const agrb::diffuse_vertex receiver{{2, 0, 0}, {-1, 0, 0}};
    scene.vertices.push_back(receiver);
    const agrb::diffuse_light light{{.5f, 0, 0}, V{1}, false};
    auto illumination = std::span(&light, 1);
    const float reference = agrb::bake_diffuse_bounce(scene.vertices, scene.triangles, illumination, 512).back().x;
    auto preview = scene.grid(agrb::diffuse_gi_quality::preview);
    auto fast = scene.grid(agrb::diffuse_gi_quality::fast);
    preview.bake(illumination);
    fast.bake(illumination);
    const auto result = [&](const agrb::preview_gi_grid &field) {
        return field.sample(receiver.position, receiver.normal);
    };
    const auto baseline = result(preview), open = result(fast);
    if (!(reference > 0 && std::abs(open.x - reference) < .3f * reference &&
          std::abs(open.x - reference) < .5f * std::abs(baseline.x - reference) && open.y == 0 && open.z == 0))
        throw std::runtime_error(
            "Exact triangle visibility did not recover the reference light through a subcell aperture");
    auto stronger = light;
    stronger.intensity *= 2.f;
    fast.bake(std::span(&stronger, 1));
    if (std::abs(result(fast).x - 2 * open.x) > 1e-5f * open.x)
        throw std::runtime_error("Cached visibility did not preserve linear relighting");
    // Add an opaque triangle pair after a successful solve; all previously visible segments must be invalidated.
    const size_t old = scene.triangles.size();
    scene.rectangle(1, -.055f, .055f, -1, 1, V{0});
    for (size_t i = old; i < scene.triangles.size(); ++i)
    {
        const auto &t = scene.triangles[i];
        fast.add_triangle(scene.vertices[t.vertices[0]], scene.vertices[t.vertices[1]], scene.vertices[t.vertices[2]],
                          t.reflectance);
    }
    fast.bake(illumination);
    if (result(fast).x > .001f * open.x) throw std::runtime_error("Fast GI leaked through the closed aperture");
}
#ifndef PROCESS_UNITTEST
int main()
{
    try
    {
        test_fast_gi();
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#endif
