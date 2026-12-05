#include <agrb/daylight.hpp>
#include <amal/half.hpp>
#include <cmath>
#include <stdexcept>

void test_daylight()
{
    const auto noon = agrb::evaluate_daylight_sun(1.2f, 0, 2);
    const auto low = agrb::evaluate_daylight_sun(.08f, 0, 2);
    const auto east = agrb::evaluate_daylight_sun(.08f, 1.5707963f, 2);
    const auto haze = agrb::evaluate_daylight_sun(1.2f, 0, 8);
    if (!(noon.illuminance_lux > 65000 && noon.illuminance_lux < 127500 && low.illuminance_lux < noon.illuminance_lux &&
          haze.illuminance_lux < noon.illuminance_lux && low.color.x / low.color.z > noon.color.x / noon.color.z &&
          east.direction.x > .99f && std::abs(east.illuminance_lux - low.illuminance_lux) < 1))
        throw std::runtime_error("daylight optical attenuation or orientation");
    auto bodies = [](float separation, float radius, float phase = -1.f) {
        return agrb::evaluate_daylight_bodies(.5f, 0, 2.5f, .005f, true, .5f + separation, 0, radius, phase);
    };
    const auto full = bodies(0, .006f), partial = bodies(.005f, .005f), annular = bodies(0, .0025f);
    if (!(full.sun.illuminance_lux == 0 && full.moon_illuminated_fraction < 1.e-6f &&
          full.unobscured_sun_lux > 0 && std::abs(partial.solar_visible_fraction - .609f) < .001f &&
          std::abs(annular.solar_visible_fraction - .75f) < .0001f && bodies(.02f, .005f).solar_visible_fraction == 1))
        throw std::runtime_error("incorrect apparent disk overlap");
    if (!(bodies(.01f,.005f,1).moon.illuminance_lux > .1f && bodies(0,.005f,0).moon.illuminance_lux == 0))
        throw std::runtime_error("moon phase illumination");
    const auto warm = agrb::daylight_temperature_color(2400), cool = agrb::daylight_temperature_color(9000);
    if (!(warm.x > warm.z && cool.z > cool.x)) throw std::runtime_error("incorrect color temperature");
    float last_zenith = 1.e9f;
    for (float degrees : {2.f, 0.f, -2.f, -4.f, -6.f, -12.f})
    {
        const auto sky = agrb::bake_daylight(degrees * .0174532925f, 2.5f);
        auto pixel = [&](unsigned face, unsigned y, unsigned channel) {
            return float(amal::half(sky.specular[4 * ((face * 32 + y) * 32 + 16) + channel]));
        };
        const float zenith = pixel(2,16,1);
        if (!(zenith > 0 && zenith < last_zenith && pixel(4,15,0) > pixel(4,15,2)))
            throw std::runtime_error("missing twilight falloff or warm solar horizon");
        last_zenith = zenith;
    }
    {
        const auto dusk = agrb::bake_daylight(-7.f * .0174532925f, 2.f);
        auto sky_rgb = [&](unsigned face, unsigned x, unsigned y) {
            amal::vec3 rgb;
            const auto start = 4 * ((face * 32 + y) * 32 + x);
            for (unsigned c = 0; c < 3; ++c) rgb[c] = float(amal::half(dusk.specular[start + c]));
            return rgb;
        };
        // Western upper sky in the waterfront camera (~19 degrees over the western horizon);
        // also check both flanks, the antisolar direction, and the zenith in scene-linear HDR.
        for (unsigned face : {0u, 1u, 2u, 4u, 5u})
            for (unsigned x : {7u, 16u, 24u})
            {
                const auto sky = sky_rgb(face, x, 10);
                if (!(sky.z > 1.25f * sky.y && sky.y > sky.x))
                    throw std::runtime_error("missing blue-hour scattering away from the twilight horizon");
            }
        const auto sunset_horizon = sky_rgb(4, 16, 15);
        const auto opposite_horizon = sky_rgb(5, 16, 15);
        if (!(sunset_horizon.x > sunset_horizon.z && sunset_horizon.y > 4 * opposite_horizon.y))
            throw std::runtime_error("missing localized sunward afterglow");
    }
    {
        const auto late = agrb::bake_daylight(-17.f * .0174532925f, 2.f);
        auto channel = [&](unsigned face, unsigned y, unsigned c) {
            return float(amal::half(late.specular[4 * ((face * 32 + y) * 32 + 16) + c]));
        };
        // At late twilight the Sun is fully below the limb for the nearby air. Multiply
        // scattered skylight retains a directional, cool band above the western horizon.
        if (!(channel(4, 14, 2) > 1.6f * channel(4, 14, 0) && channel(4, 14, 1) > 1.4f * channel(4, 10, 1) &&
              channel(4, 14, 1) > 1.5f * channel(5, 14, 1)))
            throw std::runtime_error("missing late twilight western gradient");
    }
    if (agrb::evaluate_daylight_sun(-.01f, 0, 2).illuminance_lux != 0)
        throw std::runtime_error("sun shining through the ground");
    for (float t : {2.f, 10.f})
        for (float h : {-.32f, -.21f, -.07f, 0.f, .55f, 1.5707963f})
        {
            auto maps = agrb::bake_daylight(h, t);
            if (maps.specular.size() != 4 * 6 * (1024 + 256 + 64 + 16 + 4 + 1) ||
                maps.diffuse.size() != 4 * 6 * 12 * 12)
                throw std::runtime_error("invalid daylight cube mip layout");
            for (const auto *pixels : {&maps.specular, &maps.diffuse})
                for (auto bits : *pixels)
                    if (!std::isfinite(float(amal::half(bits))) || (bits & 0x8000u))
                        throw std::runtime_error("invalid HDR daylight");
            auto at = [&](unsigned face, unsigned channel) {
                return float(amal::half(maps.specular[4 * ((face * 32 + 12) * 32 + 16) + channel]));
            };
            if (!(at(2, 1) > 0 && at(3, 1) > 0)) throw std::runtime_error("missing zenith or ground");
            if (h == .55f && t == 2 && !(at(2, 2) > at(2, 0) && at(4, 0) > at(5, 0)))
                throw std::runtime_error("missing sky chroma or circumsolar scattering");
        }
}
#ifndef PROCESS_UNITTEST
int main() { test_daylight(); }
#endif
