#include <agrb/photometric_profile.hpp>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <istream>
#include <numbers>
#include <string_view>

namespace agrb
{
    namespace
    {
        bool separator(int c)
        {
            return c == ',' || c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
        }

        // from_chars uses ASCII decimal points even when the application changes locale.
        template <typename T>
        bool number(std::istream &input, T &value)
        {
            while (separator(input.peek())) input.get();
            char token[96];
            size_t size = 0;
            for (int c = input.peek(); c != std::char_traits<char>::eof() && !separator(c); c = input.peek())
            {
                if (size == sizeof(token)) return false;
                token[size++] = static_cast<char>(input.get());
            }
            const char *first = token, *end = token + size;
            if (first != end && *first == '+') ++first;
            const auto [next, error] = std::from_chars(first, end, value);
            return error == std::errc{} && next == end && std::isfinite(value);
        }

        bool read_angles(std::istream &input, std::vector<float> &angles, size_t count)
        {
            angles.resize(count);
            for (size_t i = 0; i < count; ++i)
                if (!number(input, angles[i])) return false;
            return true;
        }

        struct bracket
        {
            size_t lo, hi;
            float t;
        };

        bracket interval(const std::vector<float> &angles, float value)
        {
            const auto upper = std::lower_bound(angles.begin(), angles.end(), value);
            if (upper == angles.end()) return {angles.size() - 1, angles.size() - 1, 0};
            const auto hi = static_cast<size_t>(upper - angles.begin());
            if (hi == 0) return {0, 0, 0};
            return {hi - 1, hi, (value - angles[hi - 1]) / (angles[hi] - angles[hi - 1])};
        }

        bool header_line(std::istream &input, std::string &line)
        {
            // LM-63-2002 limits header records to 256 characters including CR/LF.
            char record[257]{};
            if (!input.getline(record, sizeof(record))) return false;
            line = record;
            const auto last = line.find_last_not_of(" \t\r");
            line.erase(last == std::string::npos ? 0 : last + 1);
            return true;
        }
    }

    std::optional<photometric_profile> photometric_profile::read_lm63(std::istream &input, std::string &error)
    {
        auto fail = [&error](const char *reason) -> std::optional<photometric_profile> {
            error = reason;
            return std::nullopt;
        };
        std::string line;
        if (!header_line(input, line) || line != "IESNA:LM-63-2002") return fail("Expected IESNA:LM-63-2002");
        while (header_line(input, line) && !line.starts_with("TILT=")) {}
        if (line != "TILT=NONE") return fail("Expected TILT=NONE");

        photometric_profile profile;
        int lamps, vertical_count, horizontal_count, type, units;
        float lumens, width, length, height, reserved, watts;
        if (!number(input, lamps) || !number(input, lumens) || !number(input, profile._multiplier) ||
            !number(input, vertical_count) || !number(input, horizontal_count) || !number(input, type) ||
            !number(input, units) || !number(input, width) || !number(input, length) || !number(input, height) ||
            !number(input, profile._ballast) || !number(input, reserved) || !number(input, watts))
            return fail("Invalid photometry header");
        if (type != 1) return fail("Expected Type C photometry");
        if (lamps <= 0 || (lumens != -1 && lumens <= 0) || (units != 1 && units != 2) ||
            profile._multiplier <= 0 || profile._ballast < 0 || reserved != 1 || watts < 0)
            return fail("Invalid luminaire parameters");
        constexpr size_t max_samples = 4 * 1024 * 1024;
        if (vertical_count < 2 || horizontal_count < 1 ||
            static_cast<size_t>(vertical_count) > max_samples / static_cast<size_t>(horizontal_count))
            return fail("Invalid photometric grid size");
        if (!read_angles(input, profile._vertical, vertical_count) ||
            !read_angles(input, profile._horizontal, horizontal_count))
            return fail("Angles must be finite and strictly increasing");
        profile._samples.resize(static_cast<size_t>(vertical_count) * horizontal_count);
        for (float &sample : profile._samples)
        {
            if (!number(input, sample) || sample < 0) return fail("Missing or invalid candela value");
            sample = static_cast<float>(static_cast<double>(sample) * profile._multiplier * profile._ballast);
            if (!std::isfinite(sample)) return fail("Candela value out of range");
        }
        while (separator(input.peek())) input.get();
        if (input.bad() || input.peek() != std::char_traits<char>::eof()) return fail("Unexpected trailing data");
        auto result = from_absolute_samples(std::move(profile._vertical), std::move(profile._horizontal),
                                            std::move(profile._samples), profile._multiplier, profile._ballast);
        if (!result) return fail("Invalid Type C angular grid");
        error.clear();
        return result;
    }

    std::optional<photometric_profile> photometric_profile::from_absolute_samples(
        std::vector<float> vertical, std::vector<float> horizontal, std::vector<float> samples, float multiplier,
        float ballast)
    {
        constexpr size_t max_samples = 4 * 1024 * 1024;
        if (vertical.size() < 2 || horizontal.empty() || vertical.size() > max_samples / horizontal.size() ||
            samples.size() != vertical.size() * horizontal.size() || !std::isfinite(multiplier) || multiplier <= 0 ||
            !std::isfinite(ballast) || ballast < 0) return std::nullopt;
        auto ordered = [](const auto &angles) {
            for (size_t i = 0; i < angles.size(); ++i)
                if (!std::isfinite(angles[i]) || (i && angles[i] <= angles[i - 1])) return false;
            return true;
        };
        const float start = vertical.front(), end = vertical.back(), azimuth = horizontal.back();
        if (!ordered(vertical) || !ordered(horizontal) || (start != 0 && start != 90) || (end != 90 && end != 180) ||
            horizontal.front() != 0 || (azimuth != 0 && azimuth != 90 && azimuth != 180 && azimuth != 360))
            return std::nullopt;
        float peak = 0;
        for (const float cd : samples)
        {
            if (!std::isfinite(cd) || cd < 0) return std::nullopt;
            peak = std::max(peak, cd);
        }
        photometric_profile profile;
        profile._vertical = std::move(vertical);
        profile._horizontal = std::move(horizontal);
        profile._samples = std::move(samples);
        profile._multiplier = multiplier;
        profile._ballast = ballast;
        profile._peak = peak;
        return profile;
    }

    float photometric_profile::candela(float theta_radians, float phi_radians) const
    {
        if (_samples.empty() || !std::isfinite(theta_radians) || !std::isfinite(phi_radians)) return 0;
        constexpr float degrees = 180.0f / std::numbers::pi_v<float>;
        const float theta = theta_radians * degrees;
        if (theta < _vertical.front() || theta > _vertical.back()) return 0;
        float phi = std::fmod(phi_radians, 2.0f * std::numbers::pi_v<float>) * degrees;
        if (phi < 0) phi += 360.0f;
        const float extent = _horizontal.back();
        if (extent <= 180) phi = std::min(phi, 360.0f - phi);
        if (extent == 90) phi = std::min(phi, 180.0f - phi);
        const auto h = interval(_horizontal, phi), v = interval(_vertical, theta);
        auto vertical = [&](size_t row) {
            const size_t offset = row * _vertical.size();
            return std::lerp(_samples[offset + v.lo], _samples[offset + v.hi], v.t);
        };
        return std::lerp(vertical(h.lo), vertical(h.hi), h.t);
    }
}
