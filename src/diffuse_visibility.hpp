#pragma once
#include <amal/geometric.hpp>
#include <amal/trees/bvh.hpp>
#include <cmath>
#include <span>
#include <stdexcept>

namespace agrb::detail
{
    using vec = amal::vec3;
    struct triangle
    {
        vec a, ab, ac, normal;
        float area;
    };
    class visibility
    {
    public:
        explicit visibility(std::span<const triangle> geometry) : triangles(geometry)
        {
            amal::bvh::primitive_list primitives;
            primitives.reserve(geometry.size());
            for (size_t i = 0; i < geometry.size(); ++i)
            {
                const auto &t = geometry[i];
                const vec b = t.a + t.ab, c = t.a + t.ac;
                primitives.push_back({{amal::min(t.a, amal::min(b, c)), amal::max(t.a, amal::max(b, c))},
                                      static_cast<std::uint32_t>(i)});
            }
            if (!tree.build(std::move(primitives))) throw std::length_error("Too many diffuse triangles");
        }

        bool blocked(const vec &origin, const vec &direction, float distance) const
        {
            vec inverse;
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

        // Find an actual surface point for a voxel's area-weighted centroid.
        // A centroid averaged across a curved surface can lie inside its triangle shell.
        vec surface_point(vec point, vec normal) const
        {
            float best = 3.01f;
            vec result = point;
            tree.query(
                [&](const amal::bvh_bounds &box) {
                    const vec d = amal::max(vec{0}, amal::max(box.min - point, point - box.max));
                    return amal::dot(d, d) <= best;
                },
                [&](std::uint32_t id) {
                    const auto &t = triangles[id];
                    if (amal::dot(t.normal, normal) < 0.55f) return;
                    const vec d = point - t.a;
                    const vec projected = d - t.normal * amal::dot(t.normal, d);
                    const vec winding = amal::cross(t.ab, t.ac);
                    const float denom = amal::dot(winding, winding);
                    const float u = amal::dot(amal::cross(projected, t.ac), winding) / denom;
                    const float v = amal::dot(amal::cross(t.ab, projected), winding) / denom;
                    auto accept = [&](vec candidate) {
                        const vec e = candidate - point;
                        const float distance = amal::dot(e, e);
                        if (distance < best)
                        {
                            best = distance;
                            result = candidate;
                        }
                    };
                    if (u >= 0 && v >= 0 && u + v <= 1) accept(t.a + projected);
                    else
                    {
                        auto edge = [&](vec a, vec direction) {
                            const float t =
                                std::clamp(amal::dot(point - a, direction) / amal::dot(direction, direction), 0.f, 1.f);
                            accept(a + t * direction);
                        };
                        edge(t.a, t.ab);
                        edge(t.a, t.ac);
                        edge(t.a + t.ab, t.ac - t.ab);
                    }
                });
            return result;
        }

    private:
        std::span<const triangle> triangles;
        amal::bvh tree;

        static bool intersects(const triangle &t, const vec &o, const vec &d, float distance)
        {
            const vec p = amal::cross(d, t.ac);
            const float det = amal::dot(t.ab, p);
            if (std::abs(det) < 1e-8f * t.area) return false;
            const vec s = o - t.a;
            const float u = amal::dot(s, p) / det;
            if (u < 0 || u > 1) return false;
            const vec q = amal::cross(s, t.ab);
            const float v = amal::dot(d, q) / det;
            if (v < 0 || v + u > 1) return false;
            const float z = amal::dot(t.ac, q) / det;
            return z > 0 && z < distance;
        }
    };
} // namespace agrb::detail
