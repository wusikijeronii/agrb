#include <agrb/photometric_profile.hpp>
#include <cmath>
#include <iostream>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace
{
    const std::string header = "IESNA:LM-63-2002  \r\n[TEST] Synthetic regression\r\nTILT=NONE\r\n";
    auto read(const std::string &text)
    {
        std::istringstream input(text);
        std::string error;
        return agrb::photometric_profile::read_lm63(input, error);
    }
    void check(bool value, const char *message)
    {
        if (!value) throw std::runtime_error(message);
    }
    float sample(const agrb::photometric_profile &profile, float theta, float phi)
    {
        constexpr float radians = std::numbers::pi_v<float> / 180.0f;
        return profile.candela(theta * radians, phi * radians);
    }
    void near(float actual, float expected, const char *message)
    {
        check(std::abs(actual - expected) <= 0.001f, message);
    }
}

void test_photometric_profile()
{
    const auto measured = header + "1,-1,2,3,4,1,2,0,0,0\n0.75 1 0\n0 30 90\n0 60 135 360\n"
                                   "2 12 0\n2 4 0\n2 8 0\n2 12 0\n";
    const auto full = read(measured);
    check(full.has_value(), "valid absolute luminaire");
    near(full->peak_candela(), 18.0f, "peak with candela and ballast multipliers");
    near(sample(*full, 30, 0), 18, "C0");
    near(sample(*full, 30, 60), 6, "C60 asymmetric distribution");
    near(sample(*full, 15, 30), 7.5f, "interpolation on irregular angular grid");
    near(sample(*full, 30, -225), 12, "negative azimuth wraps periodically");
    near(sample(*full, 30, 360), 18, "azimuth seam");
    near(sample(*full, 91, 15), 0, "unmeasured upper hemisphere");
    near(full->candela_samples()[4], 6, "horizontal rows, absolute candela");
    const auto restored = agrb::photometric_profile::from_absolute_samples(
        full->vertical_angles_degrees(), full->horizontal_angles_degrees(), full->candela_samples(),
        full->candela_multiplier(), full->ballast_factor());
    check(restored && restored->candela_samples() == full->candela_samples(), "calibrated sample restoration");
    check(!agrb::photometric_profile::from_absolute_samples({0, 90}, {0, 90}, {1, 2}, 1, 1),
          "incomplete calibrated grid accepted");

    const auto axial = read(header + "1 -1 1 2 1 1 2 0 0 0 1 1 1 90 180 0 1 3");
    check(axial.has_value(), "upper hemisphere");
    near(sample(*axial, 135, 279), 2, "axial symmetry");
    near(sample(*axial, 45, 0), 0, "upper-only distribution");
    for (const auto [extent, azimuth, expected] : {std::tuple{90, 150, 2.f}, std::tuple{180, 240, 3.f}})
    {
        const auto p = read(header + "1 -1 1 2 2 1 2 0 0 0 1 1 1 0 90 0 " +
                            std::to_string(extent) + " 0 1 0 4");
        check(p.has_value(), "symmetry profile");
        near(sample(*p, 90, azimuth), expected, "reflected Type C plane");
    }
    for (const char *body : {"1 -1 1 2 1 2 2 0 0 0 1 1 1 0 90 0 1 2", // Type B
                             "1 -1 1 2 1 1 2 0 0 0 1 1 1 0 90 0 1",   // truncated
                             "1 -1 1 3 1 1 2 0 0 0 1 1 1 0 0 90 0 1 2 3",
                             "1 -1 1 2 2 1 2 0 0 0 1 1 1 0 90 0 45 1 2 3 4",
                             "1 -1 1 2 1 1 2 0 0 0 1 1 1 0 90 0 1 -2",
                             "1 -1 1 2 1 1 2 0 0 0 1 1 1 0 90 0 1 NAN",
                             "1 -1 1 2 1 1 2 0 0 0 1 1 1 0 90 0 1 2 extra",
                             "1 -1 1 999999999 999999999 1 2 0 0 0 1 1 1"})
        check(!read(header + body), "malformed or unsupported grid accepted");
    check(!read("IESNA:LM-63-2002\nTILT=INCLUDE\n"), "tilted photometry accepted");
}

#ifndef PROCESS_UNITTEST
int main()
{
    try { test_photometric_profile(); }
    catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
#endif
