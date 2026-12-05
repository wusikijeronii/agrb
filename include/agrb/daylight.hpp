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

    struct daylight_bodies
    {
        daylight_sun sun, moon; // Irradiance after horizon clipping, phase and eclipse.
        float unobscured_sun_lux, unobscured_full_moon_lux;
        float solar_visible_fraction; // Fraction unobscured by the moon (horizon excluded).
        float moon_illuminated_fraction;
    };
    AGRB_EXPORT daylight_bodies evaluate_daylight_bodies(float sun_elevation, float sun_azimuth, float turbidity,
        float sun_radius, bool moon_enabled, float moon_elevation, float moon_azimuth, float moon_radius,
        float moon_phase = -1.f);
    // Planckian white point in linear sRGB, normalized to unit luminance.
    AGRB_EXPORT amal::vec3 daylight_temperature_color(float kelvin);

    // Vulkan face order, RGBA16F, cosine-convolved E/pi and GGX-prefiltered radiance.
    // Azimuth zero points towards +Z. The emitter disk is kept out of both maps.
    struct daylight_maps
    {
        static constexpr unsigned specular_size = 128, levels = 8, diffuse_size = 12;
        std::vector<std::uint16_t> specular, diffuse;
    };
    AGRB_EXPORT daylight_maps bake_daylight(float elevation, float turbidity);
} // namespace agrb
