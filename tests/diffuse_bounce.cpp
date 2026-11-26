#include <agrb/diffuse_bounce.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>

void test_diffuse_bounce()
{
    const auto donor = agrb::diffuse_reflectance({1.5f, -0.2f, 0.5f}, 0.25f);
    if (std::abs(donor.x - 0.72f) > 1e-6f || donor.y != 0.0f || std::abs(donor.z - 0.36f) > 1e-6f)
        throw std::runtime_error("Donor albedo must be clamped before applying the nonmetallic fraction");

    std::vector<agrb::diffuse_vertex> vertices;
    std::vector<agrb::diffuse_triangle> triangles;
    auto plane = [&](float z, float extent, amal::vec3 rho) {
        const unsigned i = vertices.size();
        for (const auto &xy : {amal::vec2{-extent, -extent}, amal::vec2{extent, -extent}, amal::vec2{extent, extent},
                               amal::vec2{-extent, extent}})
            vertices.push_back({{xy.x, xy.y, z}, {0, 0, 1}});
        triangles.push_back({{i, i + 1, i + 2}, rho});
        triangles.push_back({{i, i + 2, i + 3}, rho});
    };
    vertices.push_back({{0, 0, 2}, {0, 0, -1}});
    plane(0, 1, {1, 0, 0});
    agrb::diffuse_light light{{0, 0, 1}, {1, 1, 1}, false};
    auto sample = [&] { return agrb::bake_diffuse_bounce(vertices, triangles, {&light, 1}, 64).front(); };
    const auto red = sample();
    if (!(red.x > 0.02f) || red.y != 0 || red.z != 0) throw std::runtime_error("Expected reflected red irradiance");
    for (auto &t : triangles) t.reflectance = {0, 1, 0};
    const auto green = sample();
    if (green.x != 0 || std::abs(green.y - red.x) > 1e-6f)
        throw std::runtime_error("Bounce did not follow donor albedo");
    light.intensity = {2, 2, 2};
    if (std::abs(sample().y - 2 * green.y) > 1e-5f)
        throw std::runtime_error("Bounce did not scale with source intensity");
    // Force interior BVH nodes. Distant black geometry cannot occlude either finite segment.
    for (unsigned i = 0; i < 8; ++i) plane(3.0f + i, 2, {0, 0, 0});
    // This bound overlaps the receiver rays, but the triangle lies outside their footprint.
    const auto first = static_cast<unsigned>(vertices.size());
    for (const auto &p : {amal::vec3{-3, -3, 1.5f}, amal::vec3{3, -3, 1.5f}, amal::vec3{-3, 1, 1.5f}})
        vertices.push_back({p, {0, 0, 1}});
    triangles.push_back({{first, first + 1, first + 2}, {0, 0, 0}});
    if (std::abs(sample().y - 2 * green.y) > 1e-5f)
        throw std::runtime_error("A missed or out-of-segment triangle occluded the receiver");

    const size_t blocker = vertices.size();
    plane(1.5f, 2, {0, 0, 0});
    if (sample().y != 0) throw std::runtime_error("Receiver saw a patch through a blocker");
    // This blocker isolates the light source from the donor instead.
    for (size_t i = blocker; i < vertices.size(); ++i) vertices[i].position.z = 0.5f;
    light.position_or_direction = {0, 0, 1};
    vertices[0].position = {0, 0, 0.25f};
    if (sample().y != 0) throw std::runtime_error("Unilluminated donor emitted indirect light");
}

#ifndef PROCESS_UNITTEST
int main()
{
    try
    {
        test_diffuse_bounce();
    }
    catch (const std::exception &err)
    {
        std::cerr << err.what() << '\n';
        return 1;
    }
}
#endif
