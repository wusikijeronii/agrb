#include <agrb/diffuse_texture.hpp>
#include <agrb/preview_gi.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
    using vec = amal::vec3;
    using tex_coord = amal::vec2;
    using sample_pair = std::array<vec, 2>;

    sample_pair bake(const agrb::diffuse_texture_material &material, bool flip, bool sun)
    {
        agrb::preview_gi_grid grid({-.3f, -1.4f, -1.4f}, {1.4f, 1.4f, 1.4f}, 24, agrb::diffuse_gi_quality::fast);
        const vec n{1, 0, 0};
        const agrb::diffuse_vertex a{{0, -1, -1}, n}, b{{0, 1, -1}, n}, c{{0, 1, 1}, n}, d{{0, -1, 1}, n};
        float u = float(flip), v = 1 - u;
        grid.add_textured_triangle(a, b, c, {tex_coord{u, 0}, tex_coord{v, 0}, tex_coord{v, 1}}, material);
        grid.add_textured_triangle(a, c, d, {tex_coord{u, 0}, tex_coord{v, 1}, tex_coord{u, 1}}, material);
        const agrb::diffuse_light light{{1, 0, 0}, vec{6}, true};
        grid.bake(sun ? std::span{&light, 1u} : std::span<const agrb::diffuse_light>{});
        return {grid.sample({.42f, -.50f, 0}, -n), grid.sample({.42f, .50f, 0}, -n)};
    }

    void check_sides(const sample_pair &samples)
    {
        if (samples[0].x < .05f || samples[1].z < .05f || samples[0].x < samples[0].z * 1.5f ||
            samples[1].z < samples[1].x * 1.5f)
            throw std::runtime_error("Colored GI did not follow the local texture UVs");
    }
} // namespace

void test_fast_gi_textures()
{
    std::array<std::array<uint8_t, 4>, 16> pixels{};
    for (unsigned i = 0; i < pixels.size(); ++i)
        pixels[i] = i < 8 ? std::array<uint8_t, 4>{255, 128, 0, 255} : std::array<uint8_t, 4>{0, 128, 255, 255};
    const agrb::diffuse_texture image(pixels.data(), 16, 1, VK_FORMAT_R8G8B8A8_UNORM);
    const auto rgb = image.sample({-.75f, .5f}, {0, 0}, true), raw = image.sample({.25f, .5f}, {0, 0}, false);
    const auto average = image.sample({.25f, .5f}, {1, 1}, true);
    if (std::abs(rgb.y - .21586f) > .0001f || std::abs(raw.y - 128.f / 255.f) > .0001f || rgb.x != 1 ||
        std::abs(average.x - .5f) > .0001f || std::abs(average.z - .5f) > .0001f)
        throw std::runtime_error("Incorrect GI texture transfer function, wrapping, or footprint");
    const float hdr_pixels[4]{3.5f, .125f, 2.f, 1.f};
    const agrb::diffuse_texture hdr(hdr_pixels, 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT);
    if (hdr.sample({0, 0}, {1, 1}, true) != vec{3.5f, .125f, 2.f})
        throw std::runtime_error("Linear HDR emission was clipped or gamma-corrected");
    std::array<std::array<uint8_t, 4>, 257> large{};
    large.back()[0] = 255;
    const agrb::diffuse_texture odd(large.data(), 257, 1, VK_FORMAT_R8G8B8A8_SRGB);
    if (std::abs(odd.sample({.5f, 0}, {1, 0}, true).x - 1.f / 257) > .000001f)
        throw std::runtime_error("Bounded reduction dropped the non-power-of-two edge");
    agrb::diffuse_texture_material mat;
    mat.emission_radiance = vec{3};
    mat.emission_map = &image;
    const auto emission = bake(mat, false, false), flipped = bake(mat, true, false);
    check_sides(emission);
    check_sides({flipped[1], flipped[0]});
    mat.emission_radiance = vec{0};
    mat.emission_map = nullptr;
    mat.albedo_map = &image;
    const auto off = bake(mat, false, false), albedo = bake(mat, false, true);
    if (off[0] != vec{0} || off[1] != vec{0}) throw std::runtime_error("Unlit textured donor added energy");
    check_sides(albedo);
    mat.albedo_map = nullptr;
    mat.metallic = 1;
    mat.metallic_roughness_map = &image;
    const auto metallic = bake(mat, false, true);
    if (metallic[0].x < .05f || metallic[0].x < 1.5f * metallic[1].x)
        throw std::runtime_error("Metallic B channel did not suppress diffuse transport");
    std::cout << "Receiver irradiance L/R (red, blue): emission " << emission[0].x << "," << emission[0].z << " / "
              << emission[1].x << "," << emission[1].z << "; mirrored " << flipped[0].x << "," << flipped[0].z << " / "
              << flipped[1].x << "," << flipped[1].z << "; albedo " << albedo[0].x << "," << albedo[0].z << " / "
              << albedo[1].x << "," << albedo[1].z << "; metallic Y " << metallic[0].y << " / " << metallic[1].y
              << "\n";
}

#ifndef PROCESS_UNITTEST
int main()
{
    try
    {
        test_fast_gi_textures();
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#endif
