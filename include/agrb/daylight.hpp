#pragma once
#include <agrb/symbol_export.h>
#include <amal/vector.hpp>
#include <cstdint>
#include <vector>

namespace agrb
{
    struct daylight_sun
    {
        amal::vec3 direction, color;
        float illuminance_lux;
    };
    AGRB_EXPORT daylight_sun evaluate_daylight_sun(float elevation, float azimuth, float turbidity);

    // Vulkan face order, RGBA16F, cosine-convolved E/pi and GGX-prefiltered radiance.
    // Azimuth zero points towards +Z. The emitter disk is kept out of both maps.
    struct daylight_maps
    {
        static constexpr unsigned specular_size = 32, levels = 6, diffuse_size = 12;
        std::vector<std::uint16_t> specular, diffuse;
    };
    AGRB_EXPORT daylight_maps bake_daylight(float elevation, float turbidity);
} // namespace agrb
