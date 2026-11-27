#include <agrb/preview_gi.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
    using V = amal::vec3;
    void plane(agrb::preview_gi_grid &grid, float x, V color, int divisions)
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

    agrb::preview_gi_grid room(V rho, int divisions, bool barrier)
    {
        agrb::preview_gi_grid grid({0, -2, -2}, {4, 2, 2}, 16);
        plane(grid, 0, rho, divisions);
        if (barrier) plane(grid, 2, {0, 0, 0}, 1);
        const agrb::diffuse_light light{{1, 0, 0}, {1, 1, 1}, false};
        grid.bake(std::span(&light, 1));
        return grid;
    }
} // namespace

void test_preview_gi()
{
    auto grid = room({0.8f, 0, 0}, 1, false);
    const V facing{-1, 0, 0};
    const V near = grid.sample({1, 0, 0}, facing), far = grid.sample({3, 0, 0}, facing);
    if (!(near.x > far.x && far.x > 0 && near.y == 0 && near.z == 0))
        throw std::runtime_error("Expected local red bounce with distance falloff");
    if (grid.sample({1, 0, 0}, {1, 0, 0}).x != 0) throw std::runtime_error("Back-facing probe received red light");
    const auto divided = room({0, 0.8f, 0}, 64, false).sample({1, 0, 0}, facing);
    if (divided.x != 0 || std::abs(divided.y - near.x) > 0.02f * near.x)
        throw std::runtime_error("Surface color or energy depends on tessellation");
    const auto partition = room({0.8f, 0, 0}, 1, true);
    if (partition.sample({1, 0, 0}, facing).x <= 0 || partition.sample({3, 0, 0}, facing).x != 0)
        throw std::runtime_error("Opaque non-donor partition did not isolate the two sides");
    const V tangent{0, 1, 0};
    if (partition.sample({2, 0, 0}, facing, tangent).x <= 0 ||
        partition.sample({2, 0, 0}, {1, 0, 0}, tangent).x != 0)
        throw std::runtime_error("Tilted shading normal changed the visible side of the partition");
    if (grid.sample({-100, 0, 0}, facing).x != 0 || grid.data().size() != 19u * 19 * 19 * 6)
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
