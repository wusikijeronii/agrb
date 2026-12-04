#include <agrb/daylight.hpp>
#include <algorithm>
#include <amal/geometric.hpp>
#include <amal/half.hpp>
#include <array>
#include <cmath>
#include <numbers>

namespace agrb
{
    namespace
    {
        using Vec = amal::vec3;
        constexpr float pi = std::numbers::pi_v<float>;
        constexpr unsigned side = daylight_maps::specular_size;

        // Preetham, Shirley & Smits, SIGGRAPH 1999, Appendix A (doi:10.1145/311535.311545).
        struct Perez
        {
            float a, b, c, d, e;
            float operator()(float height, float angle, float cosine) const
            {
                return (1 + a * std::exp(b / std::max(height, .01f))) *
                       (1 + c * std::exp(d * angle) + e * cosine * cosine);
            }
        };

        struct Sky
        {
            Vec sun, scale;
            std::array<Perez, 3> laws;
            Sky(float elevation, float t)
            {
                sun = {0, std::sin(elevation), std::cos(elevation)};
                const float z = pi / 2 - elevation, z2 = z * z, z3 = z2 * z;
                const float x = (.00165f * z3 - .00374f * z2 + .00208f * z) * t * t +
                                (-.02902f * z3 + .06377f * z2 - .03202f * z + .00394f) * t + .11693f * z3 -
                                .21196f * z2 + .06052f * z + .25885f;
                const float y = (.00275f * z3 - .00610f * z2 + .00316f * z) * t * t +
                                (-.04214f * z3 + .08970f * z2 - .04153f * z + .00515f) * t + .15346f * z3 -
                                .26756f * z2 + .06669f * z + .26688f;
                const float Y = 1000 * ((4.0453f * t - 4.9710f) * std::tan((4.f / 9 - t / 120) * (pi - 2 * z)) -
                                        .2155f * t + 2.4192f);
                laws = {{{-.0193f * t - .2592f, -.0665f * t + .0008f, -.0004f * t + .2125f, -.0641f * t - .8989f,
                          -.0033f * t + .0452f},
                         {-.0167f * t - .2608f, -.0950f * t + .0092f, -.0079f * t + .2102f, -.0441f * t - 1.6537f,
                          -.0109f * t + .0529f},
                         {.1787f * t - 1.463f, -.3554f * t + .4275f, -.0227f * t + 5.3251f, .1206f * t - 2.5771f,
                          -.067f * t + .3703f}}};
                scale = {x / laws[0](1, z, sun.y), y / laws[1](1, z, sun.y), Y / laws[2](1, z, sun.y)};
            }
            Vec operator()(Vec dir) const
            {
                const float c = std::clamp(amal::dot(dir, sun), -1.f, 1.f), g = std::acos(c);
                const float x = scale.x * laws[0](dir.y, g, c), y = scale.y * laws[1](dir.y, g, c);
                const float Y = scale.z * laws[2](dir.y, g, c), X = Y * x / std::max(.01f, y),
                            Z = Y * (1 - x - y) / std::max(.01f, y);
                return {std::max(0.f, 3.24045f * X - 1.53714f * Y - .49853f * Z),
                        std::max(0.f, -.96927f * X + 1.87601f * Y + .04156f * Z),
                        std::max(0.f, .05564f * X - .20403f * Y + 1.05723f * Z)};
            }
        };

        // Ground observer, spherical atmosphere, distances in km. Rayleigh/Mie single scattering
        // follows Bruneton & Neyret (2008); a small diffuse term approximates multiple scattering.
        struct LowSunSky
        {
            static constexpr float earth = 6371.f;
            static constexpr unsigned count = 16;
            static constexpr float rayleigh_height = 8.f, aerosol_height = 1.2f;
            const Vec rayleigh{.0058f, .0135f, .0331f};
            const float elevation, aerosol;
            const Vec sun;

            LowSunSky(float e, float turbidity)
                : elevation(e), aerosol((.04608f * turbidity - .04586f) / aerosol_height),
                  sun{0, std::sin(e), std::cos(e)} {}

            // Approximate the outward slant column of an exponential atmosphere. Recovers the
            // plane-parallel secant at high elevation and the Gaussian tangent column at the limb.
            static float outward_column(float mu, float density, float height)
            {
                const float tangent = std::sqrt(2 * height / (pi * earth));
                return density * height / (mu + tangent * std::exp(-mu / tangent));
            }

            static float sunlight_column(float mu, float height_km, float density, float scale_height)
            {
                const float outward = outward_column(std::abs(mu), density, scale_height);
                if (mu >= 0) return outward;
                const float tangent_altitude = height_km - (earth + height_km) *
                    mu * mu / (1 + std::sqrt(std::max(0.f, 1 - mu * mu)));
                if (tangent_altitude < 0) return 1.e6f;
                return 2 * outward_column(0, std::exp(-tangent_altitude / scale_height), scale_height) - outward;
            }

            Vec operator()(Vec d) const
            {
                const float cos_angle = std::clamp(amal::dot(d, sun), -1.f, 1.f);
                const float rayleigh_phase = (3 / (16 * pi)) * (1 + cos_angle * cos_angle);
                constexpr float g = .76f;
                const float mie_phase = (1 - g * g) / (4 * pi * std::pow(1 + g * g - 2 * g * cos_angle, 1.5f));
                const float projection = earth * d.y;
                const float top = 80.f * (2 * earth + 80.f);
                const float distance = top / (std::sqrt(projection * projection + top) + projection);
                Vec sum{0};
                float view_rayleigh = 0, view_aerosol = 0;
                for (unsigned i = 0; i < count; ++i)
                {
                    const float dt = distance * (2 * i + 1) / (count * count);
                    const float t = distance * (i * i + i + .5f) / (count * count);
                    const float delta = t * (t + 2 * projection);
                    const float r = std::sqrt(earth * earth + delta);
                    const float h = delta / (earth + r);
                    const float dr = std::exp(-h / rayleigh_height), da = std::exp(-h / aerosol_height);
                    const float mu = (earth * sun.y + t * cos_angle) / r;
                    const float cr = view_rayleigh + .5f * dt * dr + sunlight_column(mu, h, dr, rayleigh_height);
                    const float ca = view_aerosol + .5f * dt * da + sunlight_column(mu, h, da, aerosol_height);
                    const Vec optical_depth = rayleigh * cr + Vec{aerosol * ca};
                    const Vec transmission{std::exp(-optical_depth.x), std::exp(-optical_depth.y), std::exp(-optical_depth.z)};
                    sum += transmission * (rayleigh * (dr * rayleigh_phase) + Vec{aerosol * .9f * da * mie_phase}) * dt;
                    view_rayleigh += dt * dr;
                    view_aerosol += dt * da;
                }
                // Indirect blue skylight persists in the planet's shadow. This empirical fill
                // decays roughly a decade per three degrees, reaching an airglow floor at night.
                const float twilight = 100 * std::exp(std::min(0.f, elevation) * (180.f / pi) * .74f);
                return sum * 127500.f + Vec{.45f,.7f,1.f} * (twilight + .0003f);
            }
        };

        Vec direction(unsigned face, unsigned x, unsigned y, unsigned size)
        {
            const float s = (2 * x + 1.f) / size - 1, t = (2 * y + 1.f) / size - 1;
            const Vec d[] = {{1, -t, -s}, {-1, -t, s}, {s, 1, t}, {s, -1, -t}, {s, -t, 1}, {-s, -t, -1}};
            return amal::normalize(d[face]);
        }

        std::uint16_t texel(Vec d)
        {
            const float x = std::abs(d.x), y = std::abs(d.y), z = std::abs(d.z);
            unsigned face;
            float s, t;
            if (x >= y && x >= z)
            {
                face = d.x > 0 ? 0 : 1;
                s = (d.x > 0 ? -d.z : d.z) / x;
                t = -d.y / x;
            }
            else if (y >= z)
            {
                face = d.y > 0 ? 2 : 3;
                s = d.x / y;
                t = (d.y > 0 ? d.z : -d.z) / y;
            }
            else
            {
                face = d.z > 0 ? 4 : 5;
                s = (d.z > 0 ? d.x : -d.x) / z;
                t = -d.y / z;
            }
            auto index = [](float u) { return std::clamp(int((u + 1) * side * .5f), 0, int(side) - 1); };
            return static_cast<std::uint16_t>((face * side + index(t)) * side + index(s));
        }

        struct Tap
        {
            std::uint16_t index;
            float weight;
        };
        struct Filter
        {
            unsigned samples;
            std::vector<Tap> taps;
            Filter(unsigned size, float roughness, bool diffuse)
            {
                std::vector<Vec> directions;
                std::vector<float> weights;
                const unsigned count = diffuse ? 128 : 64;
                const float a2 = std::pow(roughness, 4.f);
                float total = 0;
                for (unsigned i = 0; i < count; ++i)
                {
                    float v = 0;
                    for (unsigned k = i, bit = 1; k; k >>= 1, ++bit)
                        if (k & 1) v += std::ldexp(1.f, -int(bit));
                    const float u = (i + .5f) / count;
                    const float h2 = (1 - u) / (1 + (a2 - 1) * u);
                    const float z = diffuse ? std::sqrt(1 - u) : 2 * h2 - 1;
                    if (z <= 0) continue;
                    const float r = std::sqrt(std::max(0.f, 1 - z * z));
                    directions.push_back({r * std::cos(2 * pi * v), r * std::sin(2 * pi * v), z});
                    weights.push_back(diffuse ? 1 : z);
                    total += weights.back();
                }
                samples = unsigned(weights.size());
                taps.reserve(6 * size * size * samples);
                for (unsigned f = 0; f < 6; ++f)
                    for (unsigned y = 0; y < size; ++y)
                        for (unsigned x = 0; x < size; ++x)
                        {
                            const Vec n = direction(f, x, y, size);
                            const Vec tangent =
                                amal::normalize(amal::cross(std::abs(n.y) < .99f ? Vec{0, 1, 0} : Vec{1, 0, 0}, n));
                            const Vec b = amal::cross(n, tangent);
                            for (unsigned j = 0; j < samples; ++j)
                            {
                                const Vec p = directions[j];
                                taps.push_back({texel(tangent * p.x + b * p.y + n * p.z), weights[j] / total});
                            }
                        }
            }
        };
        void append(std::vector<std::uint16_t> &dst, Vec value)
        {
            for (float c : {value.x, value.y, value.z, 1.f})
                dst.push_back(amal::half{std::clamp(c, 0.f, 65504.f)}.data);
        }
        void filter(std::vector<std::uint16_t> &dst, const Filter &kernel, const std::vector<Vec> &base)
        {
            for (size_t i = 0; i < kernel.taps.size(); i += kernel.samples)
            {
                Vec sum{0};
                for (unsigned j = 0; j < kernel.samples; ++j)
                {
                    const auto &tap = kernel.taps[i + j];
                    sum += base[tap.index] * tap.weight;
                }
                append(dst, sum);
            }
        }
    } // namespace

    static daylight_sun atmospheric_emitter(float elevation, float azimuth, float turbidity)
    {
        elevation = std::clamp(elevation, -pi / 2, pi / 2);
        const float y = std::sin(elevation), horizontal = std::cos(elevation);
        // Kasten-Young relative optical air mass, RGB approximation of Rayleigh and aerosol extinction.
        const float mass = 1 / (std::max(0.f, y) + .50572f * std::pow(6.07995f + std::max(0.f, elevation) * 180 / pi, -1.6364f));
        const float beta = .04608f * std::clamp(turbidity, 2.f, 10.f) - .04586f;
        auto transmittance = [&](float wavelength) {
            return std::exp(-mass * (.008735f * std::pow(wavelength, -4.08f) + beta * std::pow(wavelength, -1.3f)));
        };
        const Vec rgb{transmittance(.65f), transmittance(.55f), transmittance(.45f)};
        const float luminance = amal::dot(rgb, Vec{.2126f, .7152f, .0722f});
        return {{horizontal * std::sin(azimuth), y, horizontal * std::cos(azimuth)},
                rgb / std::max(luminance, 1.e-20f),
                127500.f * luminance};
    }

    namespace
    {
        float disk_above_horizon(float elevation, float radius)
        {
            if (elevation >= radius) return 1;
            if (elevation <= -radius) return 0;
            const float y = elevation / radius;
            return (std::acos(-y) + y * std::sqrt(1 - y * y)) / pi;
        }

        float visible_sun(double sun, double moon, double separation)
        {
            if (separation >= sun + moon) return 1;
            if (separation <= std::abs(sun - moon))
                return moon >= sun ? 0.f : float(1 - (moon * moon) / (sun * sun));
            // Intersection of two apparent circular disks in their local tangent plane.
            const double d2 = separation * separation, s2 = sun * sun, m2 = moon * moon;
            const double a = std::acos(std::clamp((d2 + s2 - m2) / (2 * separation * sun), -1., 1.));
            const double b = std::acos(std::clamp((d2 + m2 - s2) / (2 * separation * moon), -1., 1.));
            const double area = s2 * a + m2 * b - separation * sun * std::sin(a);
            return float(std::clamp(1 - area / (std::numbers::pi * s2), 0., 1.));
        }
    }

    daylight_sun evaluate_daylight_sun(float elevation, float azimuth, float turbidity)
    {
        auto sun = atmospheric_emitter(elevation, azimuth, turbidity);
        sun.illuminance_lux *= disk_above_horizon(elevation, .00465f);
        return sun;
    }

    daylight_bodies evaluate_daylight_bodies(float sun_elevation, float sun_azimuth, float turbidity,
        float sun_radius, bool moon_enabled, float moon_elevation, float moon_azimuth, float moon_radius,
        float moon_phase)
    {
        daylight_bodies bodies{};
        auto &sun = bodies.sun;
        auto &moon = bodies.moon;
        sun = atmospheric_emitter(sun_elevation, sun_azimuth, turbidity);
        moon = atmospheric_emitter(moon_elevation, moon_azimuth, turbidity);
        bodies.unobscured_sun_lux = sun.illuminance_lux;
        // Full moon near the zenith is approximately 0.25 lx at sea level in clear air.
        bodies.unobscured_full_moon_lux = moon_enabled ? moon.illuminance_lux * (.32f / 127500.f) : 0;
        const float cosine = std::clamp(amal::dot(sun.direction, moon.direction), -1.f, 1.f);
        const float separation = std::atan2(amal::length(amal::cross(sun.direction, moon.direction)), cosine);
        bodies.solar_visible_fraction = moon_enabled ? visible_sun(sun_radius, moon_radius, separation) : 1.f;
        bodies.moon_illuminated_fraction = moon_phase < 0 ? .5f * (1 - cosine) : std::clamp(moon_phase, 0.f, 1.f);
        const float alpha = std::acos(2 * bodies.moon_illuminated_fraction - 1);
        // Integrated Lambert sphere, consistent with the terminator drawn on the resolved disk.
        const float phase_law = std::max(0.f, (std::sin(alpha) + (pi - alpha) * std::cos(alpha)) / pi);
        sun.illuminance_lux *= disk_above_horizon(sun_elevation, sun_radius) * bodies.solar_visible_fraction;
        moon.illuminance_lux = bodies.unobscured_full_moon_lux * disk_above_horizon(moon_elevation, moon_radius) * phase_law;
        return bodies;
    }

    Vec daylight_temperature_color(float kelvin)
    {
        // Blackbody spectrum integrated against the CIE 1931 2-degree observer, 400–700 nm at 20 nm steps.
        static constexpr Vec observer[] = {
            {.01431f,.000396f,.06785f},{.13438f,.004f,.6456f},{.34828f,.023f,1.74706f},
            {.2908f,.06f,1.6692f},{.09564f,.13902f,.81295f},{.0049f,.323f,.272f},
            {.06327f,.71f,.07825f},{.2904f,.954f,.0203f},{.5945f,.995f,.0039f},
            {.9163f,.87f,.00165f},{1.0622f,.631f,.0008f},{.85445f,.381f,.00019f},
            {.4479f,.175f,.00002f},{.1649f,.061f,0},{.04677f,.017f,0},{.01136f,.004102f,0}};
        Vec xyz{0};
        for (unsigned i = 0; i < std::size(observer); ++i)
        {
            const double wavelength = .4 + .02 * i;
            const double power = 1.0 / (std::pow(wavelength, 5) *
                std::expm1(14387.77 / (wavelength * std::clamp(kelvin, 1000.f, 40000.f))));
            xyz += observer[i] * float(power);
        }
        const Vec rgb{std::max(0.f, 3.24045f * xyz.x - 1.53714f * xyz.y - .49853f * xyz.z),
            std::max(0.f, -.96927f * xyz.x + 1.87601f * xyz.y + .04156f * xyz.z),
            std::max(0.f, .05564f * xyz.x - .20403f * xyz.y + 1.05723f * xyz.z)};
        return rgb / amal::dot(rgb, Vec{.2126f,.7152f,.0722f});
    }

    daylight_maps bake_daylight(float elevation, float turbidity)
    {
        elevation = std::clamp(elevation, -pi / 2, pi / 2);
        turbidity = std::clamp(turbidity, 2.f, 10.f);
        const Sky sky(std::max(0.f, elevation), turbidity);
        const LowSunSky near_horizon(elevation, turbidity);
        float day = std::clamp((elevation * (180 / pi) - 4.f) / 8.f, 0.f, 1.f);
        day = day * day * (3 - 2 * day);
        const auto sun = evaluate_daylight_sun(elevation, 0, turbidity);
        std::vector<Vec> base(6 * side * side);
        Vec ground{0};
        float weight = 0;
        for (unsigned f = 0; f < 6; ++f)
            for (unsigned y = 0; y < side; ++y)
                for (unsigned x = 0; x < side; ++x)
                {
                    const Vec d = direction(f, x, y, side);
                    if (d.y <= 0) continue;
                    const float major = std::max({std::abs(d.x), std::abs(d.y), std::abs(d.z)});
                    const float w = d.y * major * major * major; // Relative solid angle times projected cosine.
                    auto &value = base[(f * side + y) * side + x];
                    if (day < 1) value = near_horizon(d) * (1 - day);
                    if (day > 0) value += sky(d) * day;
                    ground += value * w;
                    weight += w;
                }
        ground = (ground / weight + sun.color * (sun.illuminance_lux * std::max(0.f, sun.direction.y) / pi)) * .15f;
        daylight_maps maps;
        for (unsigned f = 0; f < 6; ++f)
            for (unsigned y = 0; y < side; ++y)
                for (unsigned x = 0; x < side; ++x)
                {
                    auto &value = base[(f * side + y) * side + x];
                    if (direction(f, x, y, side).y < 0) value = ground;
                    append(maps.specular, value);
                }
        static const auto kernels = [] {
            std::vector<Filter> result;
            for (unsigned i = 1; i < daylight_maps::levels; ++i)
                result.emplace_back(side >> i, float(i) / (daylight_maps::levels - 1), false);
            return result;
        }();
        static const Filter irradiance(daylight_maps::diffuse_size, 1, true);
        for (const auto &kernel : kernels) filter(maps.specular, kernel, base);
        filter(maps.diffuse, irradiance, base);
        return maps;
    }
} // namespace agrb
