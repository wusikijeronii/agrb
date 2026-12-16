#pragma once

#include <agrb/symbol_export.h>
#include <algorithm>
#include <amal/vector.hpp>
#include <array>
#include <memory>
#include <span>
#include <vector>

namespace agrb
{
    // Diffuse reflectance for the metallic-roughness model with dielectric F0 = 0.04.
    inline amal::vec3 diffuse_reflectance(const amal::vec3 &albedo, float metallic)
    {
        const amal::vec3 base{std::clamp(albedo.x, 0.0f, 1.0f), std::clamp(albedo.y, 0.0f, 1.0f),
                              std::clamp(albedo.z, 0.0f, 1.0f)};
        return base * (0.96f * (1.0f - std::clamp(metallic, 0.0f, 1.0f)));
    }

    struct diffuse_vertex
    {
        amal::vec3 position, normal;
    };
    struct diffuse_triangle
    {
        std::array<unsigned, 3> vertices;
        amal::vec3 reflectance;
        amal::vec3 emission_radiance{0.f};
    };
    // All positions are in metres. A distant light stores direction-to-light and lux.
    // A point light stores position and candela.
    class photometric_profile;
    enum class diffuse_light_shape
    {
        point,
        spot,
        rectangle
    };

    struct diffuse_light
    {
        amal::vec3 position_or_direction, intensity;
        bool distant = false;
        diffuse_light_shape shape = diffuse_light_shape::point;
        amal::vec3 direction{0, -1, 0}, reference_axis{1, 0, 0};
        // Rectangle intensity is RGB luminance in nits; half-axes are in metres.
        amal::vec3 half_axis_u{}, half_axis_v{};
        float inner_cos = 1, outer_cos = 0;
        // Absolute LM-63 candela times RGB intensity (color times user scale).
        std::shared_ptr<const photometric_profile> ies_profile;
        float ies_radius = 0.f; // Metres. Zero retains the centre-direction photometry.
        float range = 0.f; // Metres, zero for unlimited punctual lights.
    };

    // Returns incident irradiance from a single reflection, without the receiver BRDF.
    AGRB_EXPORT std::vector<amal::vec4> bake_diffuse_bounce(std::span<const diffuse_vertex> vertices,
                                                            std::span<const diffuse_triangle> triangles,
                                                            std::span<const diffuse_light> lights,
                                                            unsigned sample_count);
} // namespace agrb
