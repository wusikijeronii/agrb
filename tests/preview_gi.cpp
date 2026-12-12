#include <agrb/preview_gi.hpp>
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace
{
    using vec = amal::vec3;
    void plane(agrb::preview_gi_grid &grid, float x, vec color, int divisions)
    {
        for (int y = 0; y < divisions; ++y)
            for (int z = 0; z < divisions; ++z)
            {
                auto vertex = [&](int j, int k) {
                    return agrb::diffuse_vertex{{x, -2.0f + 4.0f * j / divisions, -2.0f + 4.0f * k / divisions},
                                                {1, 0, 0}};
                };
                auto a = vertex(y, z), b = vertex(y + 1, z), c = vertex(y + 1, z + 1), d = vertex(y, z + 1);
                grid.add_triangle(a, b, c, color);
                grid.add_triangle(a, c, d, color);
            }
    }

    agrb::preview_gi_grid room(vec rho, int divisions, bool barrier)
    {
        agrb::preview_gi_grid grid({0, -2, -2}, {4, 2, 2}, 16);
        plane(grid, 0, rho, divisions);
        if (barrier) plane(grid, 2, {0, 0, 0}, 1);
        const agrb::diffuse_light light{{1, 0, 0}, {1, 1, 1}, false};
        grid.bake(std::span(&light, 1));
        return grid;
    }

    // Sample a donor-facing arc of a smooth receiver along the actual triangle edges.
    // An occupied-cell lookup that discards all its neighboring probes produces
    // zero patches and discontinuous jumps along this arc.
    void curved_receiver()
    {
        agrb::preview_gi_grid grid({0, -2, -2}, {4, 2, 2});
        plane(grid, 0, {0.8f, 0, 0}, 16);
        constexpr unsigned rings = 24, slices = 48;
        auto vertex = [](unsigned i, unsigned j) {
            const float theta = std::numbers::pi_v<float> * i / rings;
            const float phi = 2.f * std::numbers::pi_v<float> * (j % slices) / slices;
            const vec n{std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)};
            return agrb::diffuse_vertex{vec{1.6f, 0, 0} + 0.9f * n, n};
        };
        for (unsigned i = 0; i < rings; ++i)
            for (unsigned j = 0; j < slices; ++j)
            {
                const auto a = vertex(i, j), b = vertex(i + 1, j), c = vertex(i + 1, j + 1), d = vertex(i, j + 1);
                grid.add_triangle(a, b, c, vec{0});
                grid.add_triangle(a, c, d, vec{0});
            }
        const agrb::diffuse_light light{{0.5f, 1, 0}, {1, 1, 1}, false};
        grid.bake(std::span(&light, 1));
        float minimum = 1e10f, maximum = 0, largest_jump = 0, previous = 0;
        for (unsigned j = 16; j < 32; ++j)
        {
            const auto a = vertex(12, j), b = vertex(12, j + 1);
            for (unsigned k = 0; k < 32; ++k)
            {
                const float t = k / 32.f;
                const vec p = a.position + (b.position - a.position) * t;
                const vec n = a.normal + (b.normal - a.normal) * t;
                const float e = grid.sample(p, n).x;
                if (j != 16 || k != 0) largest_jump = std::max(largest_jump, std::abs(e - previous));
                previous = e;
                minimum = std::min(minimum, e);
                maximum = std::max(maximum, e);
            }
        }
        if (!(minimum > 0.02f * maximum && largest_jump < 0.03f * maximum))
            throw std::runtime_error("Curved receiver has unlit patches or abrupt cell transitions");
    }
} // namespace

void test_preview_gi()
{
    curved_receiver();
    auto grid = room({0.8f, 0, 0}, 1, false);
    const vec facing{-1, 0, 0};
    const vec near = grid.sample({1, 0, 0}, facing), far = grid.sample({3, 0, 0}, facing);
    if (!(near.x > far.x && far.x > 0 && near.y == 0 && near.z == 0))
        throw std::runtime_error("Expected local red bounce with distance falloff");
    if (grid.sample({1, 0, 0}, {1, 0, 0}).x != 0) throw std::runtime_error("Back-facing probe received red light");
    const auto divided = room({0, 0.8f, 0}, 64, false).sample({1, 0, 0}, facing);
    if (divided.x != 0 || std::abs(divided.y - near.x) > 0.02f * near.x)
        throw std::runtime_error("Surface color or energy depends on tessellation");
    const auto partition = room({0.8f, 0, 0}, 1, true);
    if (partition.sample({1, 0, 0}, facing).x <= 0 || partition.sample({3, 0, 0}, facing).x != 0)
        throw std::runtime_error("Opaque non-donor partition did not isolate the two sides");
    const vec tangent{0, 1, 0};
    if (partition.sample({2, 0, 0}, facing, tangent).x <= 0 || partition.sample({2, 0, 0}, {1, 0, 0}, tangent).x != 0)
        throw std::runtime_error("Tilted shading normal changed the visible side of the partition");
    if (grid.sample({-100, 0, 0}, facing).x != 0 || grid.data().size() > grid.max_values(16))
        throw std::runtime_error("Unexpected bounds or probe storage");
    grid.bake({});
    if (grid.sample({1, 0, 0}, facing).x != 0) throw std::runtime_error("Rebaking without lights kept previous energy");
}

#ifndef PROCESS_UNITTEST
int main()
{
    try
    {
        test_preview_gi();
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
#endif
