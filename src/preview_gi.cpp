#include <agrb/preview_gi.hpp>
#include <amal/common.hpp>
#include <amal/geometric.hpp>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace agrb
{
    namespace
    {
        using V = amal::vec3;
        using Cell = std::array<int, 3>;
        constexpr float inf = std::numeric_limits<float>::infinity();
        constexpr unsigned max_donors = 96;

        float peak(V v) { return std::max({v.x, v.y, v.z}); }
        bool finite(V v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
        Cell voxel(V p) { return {int(std::floor(p.x)), int(std::floor(p.y)), int(std::floor(p.z))}; }
        V coordinates(Cell p) { return V{float(p[0]), float(p[1]), float(p[2])}; }
        V unit(V n)
        {
            const float length = amal::length(n);
            return length > 0 && std::isfinite(length) ? n / length : V{0.0f};
        }

        // A triangle clipped to an axis-aligned box has at most nine vertices.
        struct Polygon
        {
            std::array<V, 12> points{};
            unsigned count = 0;
        };

        Polygon clip(const Polygon &in, unsigned axis, float boundary, bool lower)
        {
            Polygon out;
            V a = in.points[in.count - 1];
            for (unsigned i = 0; i < in.count; ++i)
            {
                const V b = in.points[i];
                const float da = a[axis] - boundary, db = b[axis] - boundary;
                if ((da < 0 && db > 0) || (da > 0 && db < 0)) out.points[out.count++] = a + (b - a) * (da / (da - db));
                if (lower ? db >= 0 : db <= 0) out.points[out.count++] = b;
                a = b;
            }
            return out;
        }

        template <typename F>
        void visit_slices(const Polygon &polygon, unsigned axis, unsigned extent, F visit)
        {
            float low = polygon.points[0][axis], high = low;
            for (unsigned i = 1; i < polygon.count; ++i)
            {
                low = std::min(low, polygon.points[i][axis]);
                high = std::max(high, polygon.points[i][axis]);
            }
            if (high < 0 || low >= extent) return;
            const int first = int(std::max(0.0f, std::floor(low)));
            const int last = int(std::min(float(extent - 1), std::floor(high)));
            for (int i = first; i <= last; ++i)
            {
                if (low >= i && high <= i + 1)
                {
                    visit(i, polygon);
                    continue;
                }
                auto piece = low < i ? clip(polygon, axis, float(i), true) : polygon;
                if (piece.count < 3) continue;
                if (high > i + 1) piece = clip(piece, axis, float(i + 1), false);
                if (piece.count >= 3) visit(i, piece);
            }
        }

        struct Patch
        {
            V p, visibility_origin, normal, rho, exitance;
            float area;
            double accumulated_flux;
        };
    } // namespace

    preview_gi_grid::preview_gi_grid(V minimum, V maximum, unsigned resolution)
    {
        const V extent = maximum - minimum;
        if (!finite(minimum) || !finite(extent) || extent.x < 0 || extent.y < 0 || extent.z < 0 || !resolution ||
            resolution > max_axis_cells)
            throw std::invalid_argument("Invalid preview irradiance grid bounds or resolution");
        _cell_size = std::max(1e-6f, peak(extent) / resolution);
        _origin = minimum - V{_cell_size * 1.5f};
        size_t count = 1;
        for (unsigned i = 0; i < 3; ++i)
        {
            _dims[i] = unsigned(std::ceil(extent[i] / _cell_size)) + 3;
            count *= _dims[i];
        }
        _surfaces.resize(count);
        _occupied.resize(count);
        _field.resize(count * 6, amal::vec4{0.0f});
    }

    size_t preview_gi_grid::index(Cell p) const { return (p[2] * _dims[1] + p[1]) * _dims[0] + p[0]; }
    bool preview_gi_grid::inside(Cell p) const
    {
        return unsigned(p[0]) < _dims[0] && unsigned(p[1]) < _dims[1] && unsigned(p[2]) < _dims[2];
    }

    void preview_gi_grid::add_triangle(const diffuse_vertex &a, const diffuse_vertex &b, const diffuse_vertex &c,
                                       const V &rho)
    {
        const Polygon tri{{(a.position - _origin) / _cell_size, (b.position - _origin) / _cell_size,
                           (c.position - _origin) / _cell_size},
                          3};
        const auto &p = tri.points;
        if (!finite(p[0]) || !finite(p[1]) || !finite(p[2])) return;
        V normal = unit(amal::cross(p[1] - p[0], p[2] - p[0]));
        if (amal::dot(normal, normal) == 0) return;
        if (amal::dot(normal, a.normal + b.normal + c.normal) < 0) normal = -normal;
        unsigned axis = 0;
        for (unsigned i = 1; i < 3; ++i)
            if (std::abs(normal[i]) > std::abs(normal[axis])) axis = i;
        const unsigned face = 2 * axis + (normal[axis] < 0);
        const V color = finite(rho) ? amal::max(V{0}, amal::min(rho, V{1})) : V{0};
        auto accumulate = [&](Cell cell, const Polygon &part) {
            auto &bin = _surfaces[index(cell)][face];
            for (unsigned i = 2; i < part.count; ++i)
            {
                const V u = part.points[0], v = part.points[i - 1], w = part.points[i];
                const float area = 0.5f * amal::length(amal::cross(v - u, w - u));
                if (!(area > 0)) continue;
                bin.area += area;
                bin.position += (u + v + w) * (area / 3.0f);
                bin.normal += normal * area;
                bin.reflectance += color * area;
            }
        };
        const auto in_grid = [this](V v) {
            return v.x >= 0 && v.x < _dims[0] && v.y >= 0 && v.y < _dims[1] && v.z >= 0 && v.z < _dims[2];
        };
        if (in_grid(p[0]) && in_grid(p[1]) && in_grid(p[2]))
        {
            const auto first = voxel(p[0]);
            if (first == voxel(p[1]) && first == voxel(p[2]))
            {
                accumulate(first, tri);
                return;
            }
        }
        visit_slices(tri, 0, _dims[0], [&](int x, const Polygon &column) {
            visit_slices(column, 1, _dims[1], [&](int y, const Polygon &row) {
                visit_slices(row, 2, _dims[2], [&](int z, const Polygon &piece) { accumulate({x, y, z}, piece); });
            });
        });
    }

    bool preview_gi_grid::occluded(V start, V end) const
    {
        Cell p = voxel(start), goal = voxel(end), step{};
        const V delta = end - start;
        V next{inf}, increment{inf};
        for (unsigned i = 0; i < 3; ++i)
            if (delta[i] != 0)
            {
                step[i] = delta[i] > 0 ? 1 : -1;
                increment[i] = 1.0f / std::abs(delta[i]);
                next[i] = (float(p[i] + (step[i] > 0)) - start[i]) / delta[i];
            }
        while (p != goal)
        {
            const unsigned i = next.x <= next.y && next.x <= next.z ? 0 : next.y <= next.z ? 1 : 2;
            if (next[i] >= 1.0f) break;
            p[i] += step[i];
            next[i] += increment[i];
            if (p == goal || !inside(p)) break;
            if (_occupied[index(p)]) return true;
        }
        return false;
    }

    void preview_gi_grid::bake(std::span<const diffuse_light> lights)
    {
        if (lights.size() > max_lights) throw std::length_error("Too many preview GI lights");
        // Populate occupancy first, including non-reflecting and unlit surfaces.
        for (size_t i = 0; i < _surfaces.size(); ++i)
        {
            bool occupied = false;
            for (const auto &bin : _surfaces[i]) occupied |= bin.area > 0;
            _occupied[i] = occupied;
            std::fill_n(_field.begin() + 6 * i, 6, amal::vec4{0, 0, 0, float(occupied)});
        }
        if (lights.empty()) return;
        auto illuminate = [&](const Patch &patch, bool shadows) {
            V sum{0.0f};
            for (const auto &light : lights)
            {
                const V delta = light.distant ? light.position_or_direction
                                              : light.position_or_direction - (_origin + patch.p * _cell_size);
                const float d2 = amal::dot(delta, delta);
                if (!(d2 > 1e-14f) || !std::isfinite(d2)) continue;
                const V l = delta / std::sqrt(d2);
                const float cosine = amal::dot(l, patch.normal);
                if (cosine <= 0) continue;
                // The shadow ray cannot encounter scene geometry outside the grid.
                const float reach = std::min(std::sqrt(d2) / _cell_size, 2.0f * (max_axis_cells + 4));
                const V end = patch.p + l * (light.distant ? 2.0f * (max_axis_cells + 4) : reach);
                if (shadows && occluded(patch.visibility_origin, end)) continue;
                sum += light.intensity * (cosine / (light.distant ? 1.0f : d2));
            }
            return sum * patch.rho;
        };
        std::vector<Patch> candidates;
        double flux = 0;
        for (size_t i = 0; i < _surfaces.size(); ++i)
        {
            const V lo{float(i % _dims[0]), float(i / _dims[0] % _dims[1]), float(i / (_dims[0] * _dims[1]))};
            for (const auto &s : _surfaces[i])
            {
                if (!(s.area > 0) || !(peak(s.reflectance) > 0)) continue;
                Patch patch{};
                patch.p = amal::max(lo + V{0.0001f}, amal::min(lo + V{0.9999f}, s.position / s.area));
                patch.normal = unit(s.normal);
                patch.rho = s.reflectance / s.area;
                patch.area = s.area;
                // Offset visibility to the facing boundary of the donor cell so its
                // own discretized sheet does not shadow rays approaching at a grazing angle.
                float travel = inf;
                for (unsigned k = 0; k < 3; ++k)
                    if (patch.normal[k] != 0)
                        travel = std::min(travel, (lo[k] + (patch.normal[k] > 0) - patch.p[k]) / patch.normal[k]);
                patch.visibility_origin =
                    amal::max(lo + V{0.0001f}, amal::min(lo + V{0.9999f}, patch.p + patch.normal * travel));
                patch.exitance = illuminate(patch, false);
                const float brightness = peak(patch.exitance);
                if (!(brightness > 0) || !std::isfinite(brightness)) continue;
                flux += double(brightness) * patch.area;
                patch.accumulated_flux = flux;
                candidates.push_back(patch);
            }
        }
        std::vector<Patch> donors;
        for (size_t i = 0; i < std::min<size_t>(candidates.size(), max_donors); ++i)
        {
            Patch patch;
            if (candidates.size() <= max_donors) patch = candidates[i];
            else
            {
                const double slice = flux / max_donors;
                const auto selected = std::lower_bound(candidates.begin(), candidates.end(), (i + 0.5) * slice,
                                                       [](const Patch &p, double f) { return p.accumulated_flux < f; });
                patch = *selected;
                // A bright patch may occupy several importance strata. Keep its combined
                // solid angle and trace visibility only once.
                const size_t first = i;
                while (i + 1 < max_donors && (i + 1.5) * slice <= selected->accumulated_flux) ++i;
                patch.area = float((i - first + 1) * slice / peak(patch.exitance));
            }
            patch.exitance = illuminate(patch, true);
            if (peak(patch.exitance) > 0) donors.push_back(patch);
        }

        for (size_t i = 0; i < _surfaces.size(); ++i)
        {
            if (_field[i * 6].w != 0) continue;
            const V center =
                V{float(i % _dims[0]), float(i / _dims[0] % _dims[1]), float(i / (_dims[0] * _dims[1]))} + V{0.5f};
            for (const auto &patch : donors)
            {
                const V delta = patch.p - center;
                const float d2 = amal::dot(delta, delta);
                const V l = delta / std::sqrt(d2);
                const float cosine = -amal::dot(l, patch.normal);
                if (cosine <= 0 || occluded(center, patch.visibility_origin)) continue;
                const V energy = patch.exitance * (cosine * patch.area / (std::numbers::pi_v<float> * d2 + patch.area));
                for (unsigned k = 0; k < 3; ++k)
                    _field[i * 6 + 2 * k + (l[k] < 0)] += amal::vec4{energy * std::abs(l[k]), 0.0f};
            }
        }
    }

    V preview_gi_grid::sample(V position, V normal) const
    {
        return sample(position, normal, normal);
    }

    V preview_gi_grid::sample(V position, V geometric_normal, V shading_normal) const
    {
        const V p = (position - _origin) / _cell_size, side = unit(geometric_normal), n = unit(shading_normal);
        if (!finite(p) || p.x < 0 || p.y < 0 || p.z < 0 || p.x >= _dims[0] || p.y >= _dims[1] || p.z >= _dims[2] ||
            amal::dot(n, n) == 0 || amal::dot(side, side) == 0)
            return V{0};
        const V lookup = p + side * 0.65f - V{0.5f};
        const Cell base = voxel(lookup);
        const V f = lookup - coordinates(base);
        V result{0};
        float sum = 0;
        for (int z = 0; z <= 1; ++z)
            for (int y = 0; y <= 1; ++y)
                for (int x = 0; x <= 1; ++x)
                {
                    const Cell q{base[0] + x, base[1] + y, base[2] + z};
                    if (!inside(q)) continue;
                    const auto *v = &_field[6 * index(q)];
                    const V center = coordinates(q) + V{0.5f};
                    if (v[0].w != 0 || occluded(p, center)) continue;
                    if (_field[6 * index(voxel(p))].w != 0 && amal::dot(side, center - p) < 0) continue;
                    const float w = (x ? f.x : 1 - f.x) * (y ? f.y : 1 - f.y) * (z ? f.z : 1 - f.z);
                    for (unsigned k = 0; k < 3; ++k) result += V(v[2 * k + (n[k] < 0)]) * (w * n[k] * n[k]);
                    sum += w;
                }
        return sum > 0 ? result / sum : V{0};
    }
} // namespace agrb
