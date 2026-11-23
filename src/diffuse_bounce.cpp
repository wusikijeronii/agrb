#include <agrb/diffuse_bounce.hpp>
#include <algorithm>
#include <amal/geometric.hpp>
#include <cmath>
#include <limits>
#include <numbers>

namespace agrb
{
    namespace
    {
        using V = amal::vec3;
        constexpr float pi = std::numbers::pi_v<float>;
        struct Triangle
        {
            V a, ab, ac, center, normal, rho;
            float area;
        };
        struct Node
        {
            V lo{std::numeric_limits<float>::max()}, hi{-std::numeric_limits<float>::max()};
            unsigned first, last, left = 0, right = 0;
        };

        class Visibility
        {
        public:
            explicit Visibility(std::vector<Triangle> &geometry) : triangles(geometry) { build(0, geometry.size()); }
            bool blocked(const V &origin, const V &direction, float distance) const
            {
                V inverse;
                for (unsigned k = 0; k < 3; ++k) inverse[k] = direction[k] != 0.0f ? 1.0f / direction[k] : 0.0f;
                return hit(0, origin, direction, inverse, distance);
            }

        private:
            std::vector<Triangle> &triangles;
            std::vector<Node> nodes;
            unsigned build(unsigned first, unsigned last)
            {
                Node node;
                node.first = first;
                node.last = last;
                for (unsigned i = first; i < last; ++i)
                {
                    const auto &t = triangles[i];
                    for (auto p : {t.a, t.a + t.ab, t.a + t.ac})
                        for (unsigned k = 0; k < 3; ++k)
                        {
                            node.lo[k] = std::min(node.lo[k], p[k]);
                            node.hi[k] = std::max(node.hi[k], p[k]);
                        }
                }
                const unsigned index = nodes.size();
                nodes.push_back(node);
                if (last - first > 6)
                {
                    V ext = node.hi - node.lo;
                    unsigned k = ext.y > ext.x ? 1 : 0;
                    if (ext.z > ext[k]) k = 2;
                    const unsigned mid = first + (last - first) / 2;
                    std::nth_element(triangles.begin() + first, triangles.begin() + mid, triangles.begin() + last,
                                     [k](const Triangle &a, const Triangle &b) { return a.center[k] < b.center[k]; });
                    nodes[index].left = build(first, mid);
                    nodes[index].right = build(mid, last);
                }
                return index;
            }
            bool hit(unsigned id, const V &o, const V &d, const V &inv, float distance) const
            {
                const auto &node = nodes[id];
                float near = 0, far = distance;
                for (unsigned k = 0; k < 3; ++k)
                {
                    if (d[k] == 0.0f)
                    {
                        if (o[k] < node.lo[k] || o[k] > node.hi[k]) return false;
                        continue;
                    }
                    float a = (node.lo[k] - o[k]) * inv[k], b = (node.hi[k] - o[k]) * inv[k];
                    near = std::max(near, std::min(a, b));
                    far = std::min(far, std::max(a, b));
                    if (far < near) return false;
                }
                if (node.left) return hit(node.left, o, d, inv, distance) || hit(node.right, o, d, inv, distance);
                for (unsigned i = node.first; i < node.last; ++i)
                {
                    const auto &t = triangles[i];
                    const V p = amal::cross(d, t.ac);
                    const float det = amal::dot(t.ab, p);
                    if (std::abs(det) < 1e-8f * t.area) continue;
                    const V s = o - t.a;
                    const float u = amal::dot(s, p) / det;
                    if (u < 0 || u > 1) continue;
                    const V q = amal::cross(s, t.ab);
                    const float v = amal::dot(d, q) / det;
                    if (v < 0 || v + u > 1) continue;
                    const float z = amal::dot(t.ac, q) / det;
                    if (z > 0 && z < distance) return true;
                }
                return false;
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
            geometry.push_back(
                {a.position, ab, ac, a.position + (ab + ac) / 3.0f, normal, in.reflectance, twice_area * 0.5f});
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
