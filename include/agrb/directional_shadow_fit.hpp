#pragma once
#include <algorithm>
#include <amal/geometric.hpp>
#include <amal/matrix.hpp>
#include <cmath>
#include <limits>
#include <span>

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

        struct light_bounds
        {
            amal::vec3 low, high;
        };

        light_bounds add_bounds(const amal::mat4 &model, amal::vec3 lower, amal::vec3 upper)
        {
            auto low = amal::vec3(std::numeric_limits<float>::max());
            auto high = amal::vec3(std::numeric_limits<float>::lowest());
            for (int corner = 0; corner < 8; ++corner)
            {
                const amal::vec3 p(model * amal::vec4(corner & 1 ? upper.x : lower.x, corner & 2 ? upper.y : lower.y,
                                                      corner & 4 ? upper.z : lower.z, 1.0f));
                const amal::vec3 v{amal::dot(_x, p), amal::dot(_y, p), amal::dot(_z, p)};
                if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) continue;
                low = amal::min(low, v);
                high = amal::max(high, v);
            }
            _min = amal::min(_min, low);
            _max = amal::max(_max, high);
            return {low, high};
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

        // Crop XY around a receiver sphere, retaining upstream casters in Z.
        // Lock the light-space origin to a texel grid as the camera moves.
        bool cascade(amal::mat4 &result, amal::vec3 center, float radius, unsigned resolution,
                     std::span<const light_bounds> casters = {}) const
        {
            if (!(radius > 0) || !std::isfinite(radius) || resolution < 2 || !projection(result)) return false;
            const float scale = 1.f / radius;
            const float half = 0.5f * resolution;
            for (int i = 0; i < 3; ++i)
            {
                result[i].x = _x[i] * scale;
                result[i].y = _y[i] * scale;
            }
            result[3].x = -std::round(amal::dot(_x, center) * scale * half) / half;
            result[3].y = -std::round(amal::dot(_y, center) * scale * half) / half;
            if (!std::isfinite(result[3].x) || !std::isfinite(result[3].y)) return false;
            if (casters.empty()) return true;

            // Limit the PCSS search depth to overlapping casters. Test only XY
            // so that a caster outside the camera frustum can still contribute.
            const float x = -result[3].x * radius, y = -result[3].y * radius;
            float near_z = std::numeric_limits<float>::max(), far_z = std::numeric_limits<float>::lowest();
            for (const auto &box : casters)
            {
                if (box.low.x > x + radius || box.high.x < x - radius ||
                    box.low.y > y + radius || box.high.y < y - radius) continue;
                near_z = std::min(near_z, box.low.z);
                far_z = std::max(far_z, box.high.z);
            }
            if (near_z > far_z) return false;
            const float pad = 0.005f * std::max(2.f * radius, far_z - near_z);
            const float depth = far_z - near_z + 2.f * pad;
            for (int i = 0; i < 3; ++i) result[i].z = _z[i] / depth;
            result[3].z = (pad - near_z) / depth;
            return true;
        }

    private:
        bool _valid = false;
        amal::vec3 _x{}, _y{}, _z{};
        amal::vec3 _min{std::numeric_limits<float>::max()}, _max{std::numeric_limits<float>::lowest()};
    };
} // namespace agrb
