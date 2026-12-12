#include <agrb/daylight.hpp>
#include <algorithm>
#include <amal/geometric.hpp>
#include <amal/half.hpp>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>

namespace agrb
{
    namespace
    {
        using vec = amal::vec3;
        constexpr float pi = std::numbers::pi_v<float>;
        constexpr unsigned side = 32; // Quadrature grid for IBL integration.

        // Preetham, Shirley & Smits, SIGGRAPH 1999, Appendix A (doi:10.1145/311535.311545).
        struct perez
        {
            float a, b, c, d, e;
            float operator()(float height, float angle, float cosine) const
            {
                return (1 + a * std::exp(b / std::max(height, .01f))) *
                       (1 + c * std::exp(d * angle) + e * cosine * cosine);
            }
        };

        struct sky
        {
            vec sun, scale;
            std::array<perez, 3> laws;
            sky(float elevation, float t)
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
            vec operator()(vec dir) const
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

        // Ground observer, spherical atmosphere, distances in kilometres. The first bounce
        // retains the Rayleigh and aerosol phase functions. For further bounces, integrate
        // the incident scattering orders over solid angle at altitude (isotropic closure).
        struct atmosphere
        {
            static constexpr float earth = 6371.f, top = 80.f;
            static constexpr float rayleigh_height = 8.f, aerosol_height = 1.2f;
            static constexpr vec rayleigh{.0058f, .0135f, .0331f};
            // Broad visible-band Chappuis absorption, normalized to a 300 DU vertical column.
            // See the ozone spectrum/profile in Bruneton (2017), reference atmosphere.
            static constexpr vec ozone_absorption{.00195f, .00180f, .000085f};
            float aerosol;

            explicit atmosphere(float turbidity) : aerosol((.04608f * turbidity - .04586f) / aerosol_height) {}

            static float outward_column(float mu, float density, float scale)
            {
                const float tangent = std::sqrt(2 * scale / (pi * earth));
                return density * scale / (mu + tangent * std::exp(-mu / tangent));
            }

            // Distance through a spherical layer bounded by radius earth+boundary.
            static float inside_shell(float h, float projection, float boundary)
            {
                const float chord2 = projection * projection + (boundary - h) * (2 * earth + boundary + h);
                if (chord2 <= 0) return 0;
                const float half = std::sqrt(chord2);
                return std::max(0.f, half - projection) - std::max(0.f, -half - projection);
            }

            static float ozone_column(float h, float projection)
            {
                // Three nested shells integrate the triangular 10�40 km stratospheric ozone
                // profile, including both sides of the tangent point on a twilight solar path.
                return (inside_shell(h, projection, 37.5f) - inside_shell(h, projection, 12.5f) +
                        inside_shell(h, projection, 32.5f) - inside_shell(h, projection, 17.5f) +
                        inside_shell(h, projection, 27.5f) - inside_shell(h, projection, 22.5f)) /
                       3;
            }

            static float ozone_density(float h) { return std::max(0.f, 1 - std::abs(h - 25.f) / 15.f); }

            static float sunlight_column(float mu, float tangent_altitude, float density, float scale)
            {
                const float outward = outward_column(std::abs(mu), density, scale);
                return mu >= 0 ? outward : 2 * outward_column(0, std::exp(-tangent_altitude / scale), scale) - outward;
            }

            static vec transmit(vec depth) { return {std::exp(-depth.x), std::exp(-depth.y), std::exp(-depth.z)}; }

            template <unsigned steps, bool include_sun = true, class Diffuse>
            vec integrate(float origin_h, float view_mu, float sun_mu, float cosine, const Diffuse &diffuse) const
            {
                const float rayleigh_phase = (3 / (16 * pi)) * (1 + cosine * cosine);
                constexpr float g = .76f;
                const float mie_phase = (1 - g * g) / (4 * pi * std::pow(1 + g * g - 2 * g * cosine, 1.5f));
                const float origin_r = earth + origin_h, projection = origin_r * view_mu;
                const float delta_top = (top - origin_h) * (2 * earth + top + origin_h);
                float distance = std::sqrt(projection * projection + delta_top) - projection;
                const float ground_disc = projection * projection - origin_h * (2 * earth + origin_h);
                if (view_mu < 0 && ground_disc >= 0)
                    distance = origin_h * (2 * earth + origin_h) / (-projection + std::sqrt(ground_disc));

                vec sum{0}, view_depth{0};
                for (unsigned i = 0; i < steps; ++i)
                {
                    const float dt = distance * (2 * i + 1) / (steps * steps);
                    const float t = distance * (i * i + i + .5f) / (steps * steps);
                    const float delta = t * (t + 2 * projection);
                    const float r = std::sqrt(origin_r * origin_r + delta);
                    const float h = std::max(0.f, origin_h + delta / (origin_r + r));
                    const float dr = std::exp(-h / rayleigh_height), da = std::exp(-h / aerosol_height);
                    const float mu = (origin_r * sun_mu + t * cosine) / r;
                    const float tangent_h = h - r * mu * mu / (1 + std::sqrt(std::max(0.f, 1 - mu * mu)));
                    const vec scattering = rayleigh * dr + vec{.9f * aerosol * da};
                    const vec depth_step =
                        (rayleigh * dr + vec{aerosol * da} + ozone_absorption * ozone_density(h)) * dt;
                    const vec to_eye = transmit(view_depth + depth_step * .5f);
                    if (include_sun && (mu >= 0 || tangent_h >= 0))
                    {
                        const vec to_sun = transmit(rayleigh * sunlight_column(mu, tangent_h, dr, rayleigh_height) +
                                                    vec{aerosol * sunlight_column(mu, tangent_h, da, aerosol_height)} +
                                                    ozone_absorption * ozone_column(h, mu * r));
                        sum += to_eye * to_sun *
                               (rayleigh * (dr * rayleigh_phase) + vec{aerosol * .9f * da * mie_phase}) * dt;
                    }
                    sum += to_eye * scattering * diffuse(h, mu) * dt;
                    view_depth += depth_step;
                }
                return sum;
            }
        };

        // First-scatter mean radiance depends only on altitude and local solar elevation,
        // so all view rays (and future solar angles) can share the same small lookup table.
        struct twilight_diffuse
        {
            static constexpr int heights = 11, angles = 25;
            static constexpr float lowest = -.40f, highest = .32f;
            using radiance_field = std::array<vec, heights * angles>;
            radiance_field light{};

            explicit twilight_diffuse(const atmosphere &air)
            {
                light = angular_average<true>(air, [](float, float) { return vec{0}; });
                // Successive scattering orders dominate once the sunlit atmosphere is hidden
                // behind the terrestrial limb. Bound transport work at bake time; the final
                // directional integration adds one more order at the camera.
                radiance_field total = light;
                for (int order = 2; order <= 5; ++order)
                {
                    light = angular_average<false>(air, *this);
                    for (size_t i = 0; i < light.size(); ++i) total[i] += light[i];
                }
                light = total;
            }

            template <bool include_sun, class Diffuse>
            static radiance_field angular_average(const atmosphere &air, const Diffuse &source)
            {
                radiance_field result{};
                constexpr float edges[]{-1.f, -.35f, -.09f, 0.f, .09f, .35f, 1.f};
                for (int j = 0; j < angles; ++j)
                {
                    const float mu = lowest + (highest - lowest) * j / (angles - 1);
                    for (int i = 0; i < heights; ++i)
                    {
                        const float h = atmosphere::top * float(i * i) / ((heights - 1) * (heights - 1));
                        for (unsigned k = 1; k < std::size(edges); ++k)
                        {
                            const float v = .5f * (edges[k - 1] + edges[k]);
                            constexpr unsigned azimuths = 5;
                            const float weight = (edges[k] - edges[k - 1]) / (2 * azimuths);
                            for (unsigned a = 0; a < azimuths; ++a)
                            {
                                const float cosine = v * mu + std::sqrt((1 - v * v) * (1 - mu * mu)) *
                                                                  std::cos(pi * (a + .5f) / azimuths);
                                result[j * heights + i] +=
                                    air.integrate<16, include_sun>(h, v, mu, cosine, source) * weight;
                            }
                        }
                    }
                }
                return result;
            }

            vec operator()(float h, float mu) const
            {
                const float x = std::sqrt(std::clamp(h / atmosphere::top, 0.f, 1.f)) * (heights - 1);
                const float y = std::clamp((mu - lowest) / (highest - lowest), 0.f, 1.f) * (angles - 1);
                const int i = std::min(int(x), heights - 2), j = std::min(int(y), angles - 2);
                const auto at = [&](int row) {
                    return light[row * heights + i] * (1 - (x - i)) + light[row * heights + i + 1] * (x - i);
                };
                return at(j) * (1 - (y - j)) + at(j + 1) * (y - j);
            }
        };

        struct low_sun_sky
        {
            atmosphere air;
            const vec sun;
            const twilight_diffuse &diffuse;

            static const twilight_diffuse &cached_diffuse(float turbidity, const atmosphere &air)
            {
                struct cache
                {
                    float turbidity;
                    twilight_diffuse diffuse;
                };
                static thread_local struct cache cache{turbidity, twilight_diffuse(air)};
                if (cache.turbidity != turbidity) cache = {turbidity, twilight_diffuse(air)};
                return cache.diffuse;
            }

            low_sun_sky(float elevation, float turbidity)
                : air(turbidity),
                  sun{0, std::sin(elevation), std::cos(elevation)},
                  diffuse(cached_diffuse(turbidity, air))
            {
            }

            vec operator()(vec dir) const
            {
                const float cosine = std::clamp(amal::dot(dir, sun), -1.f, 1.f);
                const vec field = air.integrate<32>(0, dir.y, sun.y, cosine, diffuse);
                return field * 127500.f + vec{.000135f, .00021f, .0003f}; // clear-sky night airglow
            }
        };

        vec direction(unsigned face, float x, float y, unsigned size)
        {
            const float s = (2 * x + 1.f) / size - 1, t = (2 * y + 1.f) / size - 1;
            const vec d[] = {{1, -t, -s}, {-1, -t, s}, {s, 1, t}, {s, -1, -t}, {s, -t, 1}, {-s, -t, -1}};
            return amal::normalize(d[face]);
        }

        std::uint32_t texel(vec d, unsigned size = side)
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
            auto index = [size](float u) { return std::clamp(int((u + 1) * size * .5f), 0, int(size) - 1); };
            return (face * size + index(t)) * size + index(s);
        }

        // A 32-wide environment samples the first sky texel at +1.79 degrees and mixes
        // it with ground at the apparent horizon. Resolve the steep optical-depth change
        // without marching 128x128 sky rays on every face.
        template <class Evaluate>
        std::vector<vec> visible_sky(const std::vector<vec> &base, vec ground, const Evaluate &evaluate)
        {
            constexpr int size = daylight_maps::specular_size, n = side, margin = 8;
            std::vector<vec> fine(6 * size * size);
            for (int face = 0; face < 6; ++face)
            {
                const bool lateral = face != 2 && face != 3;
                std::array<vec, (side + 2) * (side + 2)> padded;
                for (int y = -1; y <= n; ++y)
                    for (int x = -1; x <= n; ++x)
                        padded[(y + 1) * (n + 2) + x + 1] =
                            base[x >= 0 && x < n && y >= 0 && y < n ? (face * n + y) * n + x
                                                                    : texel(direction(face, float(x), float(y), n))];
                for (int y = 0; y < size; ++y)
                {
                    vec *row = fine.data() + (face * size + y) * size;
                    if (face == 3 || (lateral && y >= size / 2))
                    {
                        std::fill(row, row + size, ground);
                        continue;
                    }
                    if (face == 1)
                    {
                        const vec *opposite = &fine[y * size];
                        std::reverse_copy(opposite, opposite + size, row);
                        continue;
                    }
                    const float v = (y + .5f) * n / size - .5f;
                    const int j = int(std::floor(v));
                    const float fy = v - j;
                    const bool refine = lateral && y >= size / 2 - margin;
                    std::array<vec, side + 2> limb;
                    if (refine)
                        for (int k = -1; k <= n; ++k)
                            limb[k + 1] = face >= 4 && k >= n / 2
                                              ? limb[n - k]
                                              : evaluate(direction(face, (k + .5f) * size / n - .5f, float(y), size));
                    for (int x = 0; x < size; ++x)
                    {
                        const float u = (x + .5f) * n / size - .5f;
                        const int i = int(std::floor(u));
                        const float fx = u - i;
                        if (refine) row[x] = limb[i + 1] * (1 - fx) + limb[i + 2] * fx;
                        else
                        {
                            const vec *p = &padded[(j + 1) * (n + 2) + i + 1];
                            row[x] =
                                (p[0] * (1 - fx) + p[1] * fx) * (1 - fy) + (p[n + 2] * (1 - fx) + p[n + 3] * fx) * fy;
                        }
                    }
                }
            }
            return fine;
        }

        struct tap
        {
            std::uint32_t index;
            float weight;
        };
        struct filter_kernel
        {
            unsigned samples;
            std::vector<tap> taps;
            filter_kernel(unsigned size, float roughness, bool diffuse, unsigned source_size=side, unsigned specular_samples=64)
            {
                std::vector<vec> directions;
                std::vector<float> weights;
                const unsigned count = diffuse ? 128 : specular_samples;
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
                            const vec n = direction(f, x, y, size);
                            const vec tangent =
                                amal::normalize(amal::cross(std::abs(n.y) < .99f ? vec{0, 1, 0} : vec{1, 0, 0}, n));
                            const vec b = amal::cross(n, tangent);
                            for (unsigned j = 0; j < samples; ++j)
                            {
                                const vec p = directions[j];
                                taps.push_back({texel(tangent * p.x + b * p.y + n * p.z, source_size), weights[j] / total});
                            }
                        }
            }
        };
        void append(std::vector<std::uint16_t> &dst, vec value)
        {
            for (float c : {value.x, value.y, value.z, 1.f})
                dst.push_back(amal::half{std::clamp(c, 0.f, 65504.f)}.data);
        }
        void filter(std::vector<std::uint16_t> &dst, const filter_kernel &kernel, const std::vector<vec> &base)
        {
            for (size_t i = 0; i < kernel.taps.size(); i += kernel.samples)
            {
                vec sum{0};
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
        const vec rgb{transmittance(.65f), transmittance(.55f), transmittance(.45f)};
        const float luminance = amal::dot(rgb, vec{.2126f, .7152f, .0722f});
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

    vec daylight_temperature_color(float kelvin)
    {
        // Blackbody spectrum integrated against the CIE 1931 2-degree observer, 400�700 nm at 20 nm steps.
        static constexpr vec observer[] = {
            {.01431f,.000396f,.06785f},{.13438f,.004f,.6456f},{.34828f,.023f,1.74706f},
            {.2908f,.06f,1.6692f},{.09564f,.13902f,.81295f},{.0049f,.323f,.272f},
            {.06327f,.71f,.07825f},{.2904f,.954f,.0203f},{.5945f,.995f,.0039f},
            {.9163f,.87f,.00165f},{1.0622f,.631f,.0008f},{.85445f,.381f,.00019f},
            {.4479f,.175f,.00002f},{.1649f,.061f,0},{.04677f,.017f,0},{.01136f,.004102f,0}};
        vec xyz{0};
        for (unsigned i = 0; i < std::size(observer); ++i)
        {
            const double wavelength = .4 + .02 * i;
            const double power = 1.0 / (std::pow(wavelength, 5) *
                std::expm1(14387.77 / (wavelength * std::clamp(kelvin, 1000.f, 40000.f))));
            xyz += observer[i] * float(power);
        }
        const vec rgb{std::max(0.f, 3.24045f * xyz.x - 1.53714f * xyz.y - .49853f * xyz.z),
            std::max(0.f, -.96927f * xyz.x + 1.87601f * xyz.y + .04156f * xyz.z),
            std::max(0.f, .05564f * xyz.x - .20403f * xyz.y + 1.05723f * xyz.z)};
        return rgb / amal::dot(rgb, vec{.2126f,.7152f,.0722f});
    }

    daylight_maps bake_daylight(float elevation, float turbidity)
    {
        elevation = std::clamp(elevation, -pi / 2, pi / 2);
        turbidity = std::clamp(turbidity, 2.f, 10.f);
        const struct sky sky(std::max(0.f, elevation), turbidity);
        float day = std::clamp((elevation * (180 / pi) - 4.f) / 8.f, 0.f, 1.f);
        day = day * day * (3 - 2 * day);
        std::optional<low_sun_sky> near_horizon;
        if (day < 1) near_horizon.emplace(elevation, turbidity);
        const auto sun = evaluate_daylight_sun(elevation, 0, turbidity);
        std::vector<vec> base(6 * side * side);
        vec ground{0};
        float weight = 0;
        for (unsigned f = 0; f < 6; ++f)
            for (unsigned y = 0; y < side; ++y)
                for (unsigned x = 0; x < side; ++x)
                {
                    const vec d = direction(f, x, y, side);
                    if (d.y <= 0) continue;
                    const float major = std::max({std::abs(d.x), std::abs(d.y), std::abs(d.z)});
                    const float w = d.y * major * major * major; // Relative solid angle times projected cosine.
                    auto &value = base[(f * side + y) * side + x];
                    // The disk-free atmosphere is mirror-symmetric about the solar meridian.
                    if (f == 1 || (f >= 2 && x >= side / 2))
                        value = base[((f == 1 ? 0 : f) * side + y) * side + (side - 1 - x)];
                    else
                    {
                        if (near_horizon) value = (*near_horizon)(d) * (1 - day);
                        if (day > 0) value += sky(d) * day;
                    }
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
                }
        constexpr unsigned visible = daylight_maps::specular_size;
        const auto fine = visible_sky(base, ground, [&](vec d) {
            vec value{0};
            if (near_horizon) value = (*near_horizon)(d) * (1 - day);
            if (day > 0) value += sky(d) * day;
            return value;
        });
        maps.specular.reserve(4 * 6 * visible * visible * 4 / 3);
        for (auto v : fine) append(maps.specular, v);
        static const filter_kernel narrow_lobe(visible / 2, 1.f / (daylight_maps::levels - 1), false, visible, 24);
        filter(maps.specular, narrow_lobe, fine);
        static const auto kernels = [] {
            std::vector<filter_kernel> result;
            for (unsigned i = 2; i < daylight_maps::levels; ++i)
                result.emplace_back(daylight_maps::specular_size >> i, float(i) / (daylight_maps::levels - 1), false);
            return result;
        }();
        static const filter_kernel irradiance(daylight_maps::diffuse_size, 1, true);
        for (const auto &kernel : kernels) filter(maps.specular, kernel, base);
        filter(maps.diffuse, irradiance, base);
        return maps;
    }
} // namespace agrb
