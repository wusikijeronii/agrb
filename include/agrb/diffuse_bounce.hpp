#pragma once

#include <agrb/symbol_export.h>
#include <amal/vector.hpp>
#include <array>
#include <span>
#include <vector>

namespace agrb
{
    struct diffuse_vertex
    {
        amal::vec3 position, normal;
    };
    struct diffuse_triangle
    {
        std::array<unsigned, 3> vertices;
        amal::vec3 reflectance;
    };
    // All positions are in metres. A distant light stores direction-to-light and lux.
    // A point light stores position and candela.
    struct diffuse_light
    {
        amal::vec3 position_or_direction, intensity;
        bool distant;
    };

    // Returns incident irradiance from a single reflection, without the receiver BRDF.
    AGRB_EXPORT std::vector<amal::vec4> bake_diffuse_bounce(std::span<const diffuse_vertex> vertices,
                                                            std::span<const diffuse_triangle> triangles,
                                                            std::span<const diffuse_light> lights,
                                                            unsigned sample_count);
} // namespace agrb
