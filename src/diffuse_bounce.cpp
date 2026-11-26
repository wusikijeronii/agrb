#include <agrb/diffuse_bounce.hpp>
#include <algorithm>
#include <amal/geometric.hpp>
#include <amal/trees/bvh.hpp>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace agrb
{
    namespace
    {
        using V = amal::vec3;
        constexpr float pi = std::numbers::pi_v<float>;
        struct Triangle
        {
            V a, ab, ac, normal, rho;
            float area;
        };
        class Visibility
        {
        public:
            explicit Visibility(std::span<const Triangle> geometry) : triangles(geometry)
            {
                amal::bvh::primitive_list primitives;
                primitives.reserve(geometry.size());
                for (size_t i = 0; i < geometry.size(); ++i)
                {
                    const auto &t = geometry[i];
                    const V b = t.a + t.ab, c = t.a + t.ac;
                    primitives.push_back({{amal::min(t.a, amal::min(b, c)), amal::max(t.a, amal::max(b, c))},
                                          static_cast<std::uint32_t>(i)});
                }
                if (!tree.build(std::move(primitives))) throw std::length_error("Too many diffuse triangles");
            }

            bool blocked(const V &origin, const V &direction, float distance) const
            {
                V inverse;
                for (unsigned k = 0; k < 3; ++k) inverse[k] = direction[k] != 0.0f ? 1.0f / direction[k] : 0.0f;
                bool found = false;
                tree.query(
                    [&](const amal::bvh_bounds &box) {
                        if (found) return false;
                        float t_min = 0, t_max = distance;
                        for (unsigned k = 0; k < 3; ++k)
                        {
                            if (direction[k] == 0.0f)
                            {
                                if (origin[k] < box.min[k] || origin[k] > box.max[k]) return false;
                                continue;
                            }
                            const float a = (box.min[k] - origin[k]) * inverse[k];
                            const float b = (box.max[k] - origin[k]) * inverse[k];
                            t_min = std::max(t_min, std::min(a, b));
                            t_max = std::min(t_max, std::max(a, b));
                            if (t_max < t_min) return false;
                        }
                        return true;
                    },
                    [&](std::uint32_t id) { found = intersects(triangles[id], origin, direction, distance); });
                return found;
            }

        private:
            std::span<const Triangle> triangles;
            amal::bvh tree;

            static bool intersects(const Triangle &t, const V &o, const V &d, float distance)
            {
                const V p = amal::cross(d, t.ac);
                const float det = amal::dot(t.ab, p);
                if (std::abs(det) < 1e-8f * t.area) return false;
                const V s = o - t.a;
                const float u = amal::dot(s, p) / det;
                if (u < 0 || u > 1) return false;
                const V q = amal::cross(s, t.ab);
                const float v = amal::dot(d, q) / det;
                if (v < 0 || v + u > 1) return false;
                const float z = amal::dot(t.ac, q) / det;
                return z > 0 && z < distance;
            }
        };
    } // namespace

    std::vector<amal::vec4> bake_diffuse_bounce(std::span<const diffuse_vertex> vertices,
                                                std::span<const diffuse_triangle> inputs,
                                                std::span<const diffuse_light> lights, unsigned sample_count)
    {
        std::vector<amal::vec4> irradiance(vertices.size(), amal::vec4{0.0f});
        std::vector<Triangle> geometry;
        for (const auto &in : inputs)
        {
            const auto &ids = in.vertices;
            if (*std::max_element(ids.begin(), ids.end()) >= vertices.size()) continue;
            const auto &a = vertices[ids[0]], &b = vertices[ids[1]], &c = vertices[ids[2]];
            const V ab = b.position - a.position, ac = c.position - a.position, cross = amal::cross(ab, ac);
            const float twice_area = std::sqrt(amal::dot(cross, cross));
            if (!(twice_area > 1e-15f)) continue;
            V normal = cross / twice_area;
            if (amal::dot(normal, a.normal + b.normal + c.normal) < 0) normal = -normal;
            geometry.push_back({a.position, ab, ac, normal, in.reflectance, twice_area * 0.5f});
        }
        if (geometry.empty() || !sample_count || lights.empty()) return irradiance;
        Visibility visibility(geometry);
        std::vector<float> cumulative;
        float area = 0;
        for (const auto &t : geometry)
        {
            if (std::max({t.rho.x, t.rho.y, t.rho.z}) > 0) area += t.area;
            cumulative.push_back(area);
        }
        if (!(area > 0)) return irradiance;
        const float weight = area / sample_count;
        const float eps = std::max(1e-8f, std::sqrt(area) * 1e-5f);
        for (unsigned s = 0; s < sample_count; ++s)
        {
            const auto it = std::upper_bound(cumulative.begin(), cumulative.end(), (s + 0.5f) * weight);
            const auto &t = geometry[std::min<size_t>(it - cumulative.begin(), geometry.size() - 1)];
            const float r1 = std::sqrt(std::fmod((s + 0.5f) * 0.754877666f, 1.0f));
            const float r2 = std::fmod((s + 0.5f) * 0.569840296f, 1.0f);
            const V p = t.a + t.ab * (r1 * (1 - r2)) + t.ac * (r1 * r2) + t.normal * eps;
            V direct{0.0f};
            for (const auto &light : lights)
            {
                const V delta = light.distant ? light.position_or_direction : light.position_or_direction - p;
                const float d2 = amal::dot(delta, delta);
                if (!(d2 > 1e-16f)) continue;
                const float length = std::sqrt(d2);
                const V l = delta / length;
                const float cosine = amal::dot(l, t.normal);
                if (cosine > 0 && !visibility.blocked(p, l, light.distant ? 1e30f : length - eps))
                    direct += light.intensity * (cosine / (light.distant ? 1.0f : d2));
            }
            const V exitance = t.rho * direct;
            if (std::max({exitance.x, exitance.y, exitance.z}) <= 0) continue;
            for (size_t i = 0; i < vertices.size(); ++i)
            {
                const auto &recv = vertices[i];
                const V o = recv.position + recv.normal * eps, delta = p - o;
                const float d2 = amal::dot(delta, delta);
                if (d2 <= eps * eps) continue;
                const float length = std::sqrt(d2);
                const V l = delta / length;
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
