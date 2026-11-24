#pragma once
#include <algorithm>
#include <amal/geometric.hpp>
#include <amal/matrix.hpp>
#include <cmath>
#include <limits>

namespace agrb
{
    // Tight orthographic fit for a Vulkan shadow map (+XY clip coordinates, depth in [0,1]).
    class directional_shadow_fit
    {
    public:
        explicit directional_shadow_fit(const amal::vec3 &direction_to_light)
        {
            const float length = amal::length(direction_to_light);
            if (!(length > 0.0f && std::isfinite(length))) return;
            _z = -direction_to_light / length;
            const amal::vec3 up = std::abs(_z.y) > 0.95f ? amal::vec3(1, 0, 0) : amal::vec3(0, 1, 0);
            _x = amal::normalize(amal::cross(up, _z));
            _y = amal::cross(_z, _x);
            _valid = true;
        }

        void add_bounds(const amal::mat4 &model, amal::vec3 lower, amal::vec3 upper)
        {
            for (int corner = 0; corner < 8; ++corner)
            {
                const amal::vec3 p(model * amal::vec4(corner & 1 ? upper.x : lower.x, corner & 2 ? upper.y : lower.y,
                                                      corner & 4 ? upper.z : lower.z, 1.0f));
                const amal::vec3 v{amal::dot(_x, p), amal::dot(_y, p), amal::dot(_z, p)};
                if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) continue;
                _min = amal::min(_min, v);
                _max = amal::max(_max, v);
            }
        }

        bool projection(amal::mat4 &result) const
        {
            if (!_valid || _min.x > _max.x) return false;
            const auto extent = _max - _min;
            const float padding = std::max({extent.x, extent.y, extent.z, 1e-4f}) * 0.005f;
            const amal::vec3 low = _min - amal::vec3(padding);
            const amal::vec3 size = extent + amal::vec3(2.0f * padding);
            const auto x = _x * (2.0f / size.x), y = _y * (2.0f / size.y), z = _z / size.z;
            result = amal::mat4(1.0f);
            for (int i = 0; i < 3; ++i) result[i] = {x[i], y[i], z[i], 0};
            result[3] = {-1.0f - 2.0f * low.x / size.x, -1.0f - 2.0f * low.y / size.y, -low.z / size.z, 1};
            return true;
        }

    private:
        bool _valid = false;
        amal::vec3 _x{}, _y{}, _z{};
        amal::vec3 _min{std::numeric_limits<float>::max()}, _max{std::numeric_limits<float>::lowest()};
    };
} // namespace agrb
