#pragma once

#include <agrb/diffuse_bounce.hpp>
#include <agrb/photometric_profile.hpp>
#include <amal/geometric.hpp>
#include <cmath>

namespace agrb::detail
{
    inline float photometric_factor(const diffuse_light &light, amal::vec3 light_to_surface, float distance)
    {
        using vec = amal::vec3;
        const float norm = amal::length(light.direction);
        if (!(norm > 0)) return 0;
        const vec nadir = light.direction / norm;
        const float cosine = std::clamp(amal::dot(nadir, light_to_surface), -1.f, 1.f);
        if (!light.ies_profile)
        {
            if (light.inner_cos <= light.outer_cos) return cosine >= light.outer_cos ? 1.f : 0.f;
            const float t = std::clamp((cosine - light.outer_cos) / (light.inner_cos - light.outer_cos), 0.f, 1.f);
            return t * t;
        }
        vec c0 = light.reference_axis - nadir * amal::dot(nadir, light.reference_axis);
        if (amal::dot(c0, c0) < 1e-8f) c0 = amal::cross(std::abs(nadir.y) < 0.9f ? vec{0, 1, 0} : vec{1, 0, 0}, nadir);
        c0 = amal::normalize(c0);
        const vec local{amal::dot(c0, light_to_surface), amal::dot(amal::cross(-nadir, c0), light_to_surface), cosine};
        auto sample = [&](vec d) {
            const float phi = std::abs(d.x) + std::abs(d.y) < 1e-7f ? 0.f : std::atan2(d.y, d.x);
            return light.ies_profile->candela(std::acos(std::clamp(d.z, -1.f, 1.f)), phi);
        };
        if (!(light.ies_radius > 0)) return sample(local);
        // Match the apparent disk in local_ies_candela, in the light's C0 frame.
        using vec2 = amal::vec2;
        const vec2 taps[] = {
#include <agrb/shaders/ies_disk.inc>
        };
        const float radial = std::sqrt(local.x * local.x + local.y * local.y);
        const vec2 h = radial > 1e-6f ? vec2{local.x, local.y} / radial : vec2{1, 0};
        const vec k{(cosine - 1.f) * h.x, (cosine - 1.f) * h.y, -radial};
        const float radius = std::min(light.ies_radius / distance, 1.f);
        const vec du = (vec{1, 0, 0} + k * h.x) * radius, dv = (vec{0, 1, 0} + k * h.y) * radius;
        float sum = 0;
        for (const vec2 tap : taps) sum += sample(amal::normalize(local + du * tap.x + dv * tap.y));
        return sum / float(std::size(taps));
    }

    // Integral of projected solid angle over the rectangle above the receiver horizon.
    inline float rectangle_form_factor(amal::vec3 center, amal::vec3 u, amal::vec3 v, amal::vec3 n,
                                       amal::vec3 &visible_center)
    {
        using vec = amal::vec3;
        const std::array<vec, 4> corners{center - u - v, center + u - v, center + u + v, center - u + v};
        std::array<vec, 6> polygon;
        unsigned count = 0;
        vec a = corners.back();
        for (const vec b : corners)
        {
            const float da = amal::dot(n, a), db = amal::dot(n, b);
            if ((da < 0 && db > 0) || (da > 0 && db < 0)) polygon[count++] = a + (b - a) * (da / (da - db));
            if (db >= 0) polygon[count++] = b;
            a = b;
        }
        if (count < 3) return 0;
        vec integral{0};
        visible_center = vec{0};
        a = amal::normalize(polygon[count - 1]);
        for (unsigned i = 0; i < count; ++i)
        {
            visible_center += polygon[i] / float(count);
            const vec b = amal::normalize(polygon[i]), c = amal::cross(a, b);
            const float sine = amal::length(c);
            if (sine > 0) integral += c * (std::atan2(sine, amal::dot(a, b)) / sine);
            a = b;
        }
        return 0.5f * std::abs(amal::dot(n, integral));
    }

    template <class Visible>
    float extended_illuminance(const diffuse_light &light, amal::vec3 position, amal::vec3 normal, bool shadows,
                               Visible visible)
    {
        using vec = amal::vec3;
        const vec center = light.position_or_direction - position;
        if (light.shape != diffuse_light_shape::rectangle)
        {
            const float d2 = amal::dot(center, center);
            if (!(d2 > 0)) return 0;
            const vec l = center / std::sqrt(d2);
            const float cosine = amal::dot(normal, l);
            if (!(cosine > 0)) return 0;
            float factor = cosine / std::max(d2, 1e-8f);
            if (light.range > 0.f)
            {
                const float t = d2 / (light.range * light.range);
                if (t >= 1.f) return 0.f;
                factor *= (1.f - t*t) * (1.f - t*t);
            }
            if (light.shape != diffuse_light_shape::point || light.ies_profile)
                factor *= photometric_factor(light, -l, std::sqrt(d2));
            return factor > 0 && (!shadows || visible(center)) ? factor : 0;
        }
        const vec u = light.half_axis_u, v = light.half_axis_v, area = amal::cross(u, v);
        if (!(amal::dot(area, -center) > 0)) return 0;
        vec clipped_center;
        const float projected = rectangle_form_factor(center, u, v, normal, clipped_center);
        if (!shadows || !(projected > 0)) return projected;
        // The analytic form factor handles proximity. Gauss weights estimate only
        // the fraction of the flux visible through intervening geometry.
        constexpr float nodes[]{-.86113631f, -.33998104f, .33998104f, .86113631f};
        constexpr float weights[]{.34785485f, .65214515f, .65214515f, .34785485f};
        double total = 0, lit = 0;
        for (unsigned i = 0; i < 4; ++i)
            for (unsigned j = 0; j < 4; ++j)
            {
                const vec d = center + nodes[i] * u + nodes[j] * v;
                const double d2 = amal::dot(d, d);
                const double cosine = amal::dot(normal, d);
                if (!(cosine > 0 && d2 > 0)) continue;
                // dot(area normal, -d) is constant on this planar emitter and cancels.
                const double weight = cosine * weights[i] * weights[j] / (d2 * d2);
                total += weight;
                if (visible(d)) lit += weight;
            }
        return projected * (total > 0 ? float(lit / total) : float(visible(clipped_center)));
    }
} // namespace agrb::detail
