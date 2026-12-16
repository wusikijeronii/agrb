#include <agrb/diffuse_bounce.hpp>
#include <algorithm>
#include <amal/geometric.hpp>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include "diffuse_illumination.hpp"
#include "diffuse_visibility.hpp"

namespace agrb
{
    namespace
    {
        using vec = amal::vec3;
        constexpr float pi = std::numbers::pi_v<float>;
        using detail::triangle;
        using detail::visibility;
    } // namespace

    std::vector<amal::vec4> bake_diffuse_bounce(std::span<const diffuse_vertex> vertices,
                                                std::span<const diffuse_triangle> inputs,
                                                std::span<const diffuse_light> lights, unsigned sample_count)
    {
        std::vector<amal::vec4> irradiance(vertices.size(), amal::vec4{0.0f});
        std::vector<triangle> geometry;
        std::vector<const diffuse_triangle *> sources;
        bool emissive = false;
        for (const auto &in : inputs)
        {
            const auto &ids = in.vertices;
            if (*std::max_element(ids.begin(), ids.end()) >= vertices.size()) continue;
            const auto &a = vertices[ids[0]], &b = vertices[ids[1]], &c = vertices[ids[2]];
            const vec ab = b.position - a.position, ac = c.position - a.position, cross = amal::cross(ab, ac);
            const float twice_area = std::sqrt(amal::dot(cross, cross));
            if (!(twice_area > 1e-15f)) continue;
            vec normal = cross / twice_area;
            if (amal::dot(normal, a.normal + b.normal + c.normal) < 0) normal = -normal;
            geometry.push_back({a.position, ab, ac, normal, twice_area * 0.5f});
            sources.push_back(&in);
            const vec e = in.emission_radiance;
            emissive |= std::max({e.x, e.y, e.z}) > 0;
        }
        if (geometry.empty() || !sample_count || (lights.empty() && !emissive)) return irradiance;
        class visibility visibility(geometry);
        std::vector<float> cumulative;
        float area = 0;
        for (size_t i = 0; i < geometry.size(); ++i)
        {
            const vec rho = lights.empty() ? vec{0} : sources[i]->reflectance, e = sources[i]->emission_radiance;
            if (std::max({rho.x, rho.y, rho.z, e.x, e.y, e.z}) > 0) area += geometry[i].area;
            cumulative.push_back(area);
        }
        if (!(area > 0)) return irradiance;
        const float weight = area / sample_count;
        const float eps = std::max(1e-8f, std::sqrt(area) * 1e-5f);
        for (unsigned s = 0; s < sample_count; ++s)
        {
            const auto it = std::upper_bound(cumulative.begin(), cumulative.end(), (s + 0.5f) * weight);
            const size_t id = std::min<size_t>(it - cumulative.begin(), geometry.size() - 1);
            const auto &t = geometry[id];
            const float r1 = std::sqrt(std::fmod((s + 0.5f) * 0.754877666f, 1.0f));
            const float r2 = std::fmod((s + 0.5f) * 0.569840296f, 1.0f);
            const vec p = t.a + t.ab * (r1 * (1 - r2)) + t.ac * (r1 * r2) + t.normal * eps;
            vec direct{0.0f};
            for (const auto &light : lights)
            {
                if (!light.distant && (light.shape != diffuse_light_shape::point || light.ies_profile || light.range > 0.f))
                {
                    const float lux = detail::extended_illuminance(light, p, t.normal, true, [&](vec delta) {
                        const float len = amal::length(delta);
                        return len > 0 && !visibility.blocked(p, delta / len, len - eps);
                    });
                    direct += light.intensity * lux;
                    continue;
                }
                const vec delta = light.distant ? light.position_or_direction : light.position_or_direction - p;
                const float d2 = amal::dot(delta, delta);
                if (!(d2 > 1e-16f)) continue;
                const float length = std::sqrt(d2);
                const vec l = delta / length;
                const float cosine = amal::dot(l, t.normal);
                if (cosine > 0 && !visibility.blocked(p, l, light.distant ? 1e30f : length - eps))
                    direct += light.intensity * (cosine / (light.distant ? 1.0f : d2));
            }
            const vec exitance = sources[id]->reflectance * direct + pi * amal::max(vec{0}, sources[id]->emission_radiance);
            if (std::max({exitance.x, exitance.y, exitance.z}) <= 0) continue;
            for (size_t i = 0; i < vertices.size(); ++i)
            {
                const auto &recv = vertices[i];
                const vec o = recv.position + recv.normal * eps, delta = p - o;
                const float d2 = amal::dot(delta, delta);
                if (d2 <= eps * eps) continue;
                const float length = std::sqrt(d2);
                const vec l = delta / length;
                const float cs = amal::dot(t.normal, -l), cr = amal::dot(recv.normal, l);
                if (cs <= 0 || cr <= 0 || visibility.blocked(o, l, length - eps)) continue;
                // Finite patch solid angle approaches pi near a patch instead of diverging.
                const float factor = cs * cr * weight / (pi * d2 + weight);
                irradiance[i] += amal::vec4{exitance * factor, 0.0f};
            }
        }
        return irradiance;
    }
} // namespace agrb
