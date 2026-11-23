#pragma once

#include <agrb/symbol_export.h>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace agrb
{
    // Far-field Type C photometry from LM-63-2002 files with TILT=NONE.
    class photometric_profile
    {
    public:
        AGRB_EXPORT static std::optional<photometric_profile> read_lm63(std::istream &input, std::string &error);

        // Restore calibrated candela without applying the recorded calibration factors a second time.
        AGRB_EXPORT static std::optional<photometric_profile> from_absolute_samples(
            std::vector<float> vertical_degrees, std::vector<float> horizontal_degrees, std::vector<float> candela,
            float candela_multiplier, float ballast_factor);

        // Absolute candela. Theta is measured from nadir, phi from the C0 plane.
        AGRB_EXPORT float candela(float theta_radians, float phi_radians) const;
        // Samples are row-major: a contiguous row of vertical measurements at each horizontal angle.
        const std::vector<float> &vertical_angles_degrees() const { return _vertical; }
        const std::vector<float> &horizontal_angles_degrees() const { return _horizontal; }
        const std::vector<float> &candela_samples() const { return _samples; }
        float peak_candela() const { return _peak; }
        float candela_multiplier() const { return _multiplier; }
        float ballast_factor() const { return _ballast; }

    private:
        std::vector<float> _vertical, _horizontal, _samples;
        float _peak = 0.0f, _multiplier = 1.0f, _ballast = 1.0f;
    };
}
