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
    for (float t : {2.f, 10.f})
        for (float h : {0.f, .55f, 1.5707963f})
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
