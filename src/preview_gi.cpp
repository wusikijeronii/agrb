#include <agrb/preview_gi.hpp>
#include <amal/common.hpp>
#include <amal/geometric.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <future>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include "diffuse_illumination.hpp"
#include "diffuse_visibility.hpp"

namespace agrb
{
    namespace
    {
        using vec = amal::vec3;
        using cell_index = std::array<int, 3>;
        constexpr float inf = std::numeric_limits<float>::infinity();
        constexpr unsigned max_donors = 96;

        float peak(vec v) { return std::max({v.x, v.y, v.z}); }
        bool finite(vec v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
        cell_index voxel(vec p) { return {int(std::floor(p.x)), int(std::floor(p.y)), int(std::floor(p.z))}; }
        vec coordinates(cell_index p) { return vec{float(p[0]), float(p[1]), float(p[2])}; }
        vec unit(vec n)
        {
            const float length = amal::length(n);
            return length > 0 && std::isfinite(length) ? n / length : vec{0.0f};
        }

        // A triangle clipped to an axis-aligned box has at most nine vertices.
        struct polygon
        {
            std::array<vec, 12> points{};
            unsigned count = 0;
        };

        polygon clip(const polygon &in, unsigned axis, float boundary, bool lower)
        {
            polygon out;
            vec a = in.points[in.count - 1];
            for (unsigned i = 0; i < in.count; ++i)
            {
                const vec b = in.points[i];
                const float da = a[axis] - boundary, db = b[axis] - boundary;
                if ((da < 0 && db > 0) || (da > 0 && db < 0)) out.points[out.count++] = a + (b - a) * (da / (da - db));
                if (lower ? db >= 0 : db <= 0) out.points[out.count++] = b;
                a = b;
            }
            return out;
        }

        template <typename F>
        void visit_slices(const polygon &polygon, unsigned axis, unsigned extent, F visit)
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

        vec diffuse_color(vec rho) { return finite(rho) ? amal::clamp(rho, vec{0}, vec{1}) : vec{0}; }
        vec emitted_color(vec Le) { return finite(Le) ? amal::max(Le, vec{0}) : vec{0}; }

        struct patch
        {
            vec p, visibility_origin, normal, rho, emission, exitance;
            float area;
            double accumulated_flux;
            size_t id;
            unsigned char *visibility;
        };
    } // namespace

    struct preview_gi_grid::fast_geometry
    {
        struct colors
        {
            vec rho{0}, emission{0};
        };
        struct material
        {
            colors value;
            // Total clipped area of this material in each surface orientation bin.
            std::unordered_map<size_t, double> area;
        };
        std::unordered_map<std::uint64_t, material> materials;
        std::unordered_map<size_t, colors> bin_colors;
        bool palette_dirty = false, palette_emits = false;
        std::uint64_t builds = 0;
        std::vector<vec> receiver_points, donor_points;
        std::vector<detail::triangle> triangles;

        void update_palette()
        {
            if (!palette_dirty) return;
            bin_colors.clear();
            palette_emits = false;
            // Reconstruct from area weights rather than accumulated edit deltas.
            for (const auto &[id, m] : materials)
            {
                palette_emits |= peak(m.value.emission) > 0 && !m.area.empty();
                for (const auto &[bin, area] : m.area)
                {
                    auto &sum = bin_colors[bin];
                    sum.rho += m.value.rho * float(area);
                    sum.emission += m.value.emission * float(area);
                }
            }
            palette_dirty = false;
        }

        // Area-integrated emission per occupied orientation bin. Allocate only if a mesh emits.
        std::vector<vec> emission;
        std::optional<detail::visibility> tree;
        // Keep recently displaced donors too. Moving a light can change importance
        // strata back and forth without changing any probe-to-surface segment.
        struct probe_visibility
        {
            std::vector<unsigned char> samples;
            size_t last_used = 0;
        };
        size_t solve = 0;
        std::unordered_map<size_t, probe_visibility> visibility;

        // Unit-intensity illuminance at a fixed donor, before material response.
        // Changes to colour and power therefore need no new visibility queries.
        struct light_cache
        {
            diffuse_light source{};
            std::unordered_map<size_t, float> lux;

            void prepare(const diffuse_light &next)
            {
                const auto &s = source;
                if (s.position_or_direction != next.position_or_direction || s.distant != next.distant ||
                    s.shape != next.shape || s.direction != next.direction || s.reference_axis != next.reference_axis ||
                    s.half_axis_u != next.half_axis_u || s.half_axis_v != next.half_axis_v ||
                    s.inner_cos != next.inner_cos || s.outer_cos != next.outer_cos || s.range != next.range ||
                    s.ies_radius != next.ies_radius || s.ies_profile != next.ies_profile || lux.size() > 1024)
                    lux.clear();
                source = next;
            }
        };
        std::vector<light_cache> direct;

        bool blocked(vec from, vec to) const
        {
            const vec d = to - from;
            const float length = amal::length(d);
            // Coordinates are in cells. The inward clipping covers floating-point
            // error when rays terminate exactly on their own source/receiver triangle.
            constexpr float epsilon = 0.0002f;
            if (!(length > 2 * epsilon)) return false;
            const vec ray = d / length;
            return tree->blocked(from + epsilon * ray, ray, length - 2 * epsilon);
        }
    };

    preview_gi_grid::preview_gi_grid(vec minimum, vec maximum, unsigned resolution)
        : preview_gi_grid(minimum, maximum, resolution, diffuse_gi_quality::preview)
    {
    }

    preview_gi_grid::preview_gi_grid(const preview_gi_grid &other)
        : _origin(other._origin),
          _cell_size(other._cell_size),
          _dims(other._dims),
          _surfaces(other._surfaces),
          _occupied(other._occupied),
          _field(other._field)
    {
        if (other._fast)
        {
            _fast = std::make_unique<fast_geometry>();
            _fast->triangles = other._fast->triangles;
            _fast->emission = other._fast->emission;
            _fast->materials = other._fast->materials;
            _fast->palette_dirty = true;
        }
    }

    preview_gi_grid &preview_gi_grid::operator=(const preview_gi_grid &other)
    {
        if (this != &other) *this = preview_gi_grid(other);
        return *this;
    }

    preview_gi_grid::~preview_gi_grid() = default;
    preview_gi_grid::preview_gi_grid(preview_gi_grid &&) noexcept = default;
    preview_gi_grid &preview_gi_grid::operator=(preview_gi_grid &&) noexcept = default;

    preview_gi_grid::preview_gi_grid(vec minimum, vec maximum, unsigned resolution, diffuse_gi_quality quality)
    {
        const vec extent = maximum - minimum;
        if (!finite(minimum) || !finite(extent) || extent.x < 0 || extent.y < 0 || extent.z < 0 || !resolution ||
            resolution > max_axis_cells)
            throw std::invalid_argument("Invalid preview irradiance grid bounds or resolution");
        if (quality == diffuse_gi_quality::fast) _fast = std::make_unique<fast_geometry>();
        _cell_size = std::max(1e-6f, peak(extent) / resolution);
        _origin = minimum - vec{_cell_size * 1.5f};
        size_t count = 1;
        for (unsigned i = 0; i < 3; ++i)
        {
            _dims[i] = std::min(resolution, unsigned(std::ceil(extent[i] / _cell_size))) + 3;
            count *= _dims[i];
        }
        _surfaces.resize(count);
        _occupied.resize(count);
        _field.resize(count * 6, amal::vec4{0.0f});
    }

    size_t preview_gi_grid::index(cell_index p) const { return (p[2] * _dims[1] + p[1]) * _dims[0] + p[0]; }
    bool preview_gi_grid::inside(cell_index p) const
    {
        return unsigned(p[0]) < _dims[0] && unsigned(p[1]) < _dims[1] && unsigned(p[2]) < _dims[2];
    }

    void preview_gi_grid::add_triangle(const diffuse_vertex &a, const diffuse_vertex &b, const diffuse_vertex &c,
                                       const vec &rho)
    {
        add_triangle(a, b, c, rho, vec{0});
    }

    void preview_gi_grid::add_triangle(const diffuse_vertex &a, const diffuse_vertex &b, const diffuse_vertex &c,
                                       const vec &rho, const vec &emission_radiance)
    {
        ingest(a, b, c, rho, emission_radiance, nullptr);
    }

    void preview_gi_grid::add_triangle(const diffuse_vertex &a, const diffuse_vertex &b, const diffuse_vertex &c,
                                       const vec &rho, const vec &emission_radiance, std::uint64_t material_id)
    {
        ingest(a, b, c, rho, emission_radiance, &material_id);
    }

    void preview_gi_grid::add_textured_triangle(const diffuse_vertex &a, const diffuse_vertex &b,
                                                const diffuse_vertex &c, const std::array<amal::vec2, 3> &uv,
                                                const diffuse_texture_material &material)
    {
        ingest(a, b, c, vec{0}, material.emission_radiance, nullptr, &uv, &material);
    }

    bool preview_gi_grid::set_material(std::uint64_t id, const vec &rho, const vec &emission)
    {
        if (!_fast) return false;
        auto it = _fast->materials.find(id);
        if (it == _fast->materials.end()) return false;
        auto &value = it->second.value;
        const fast_geometry::colors updated{diffuse_color(rho), emitted_color(emission)};
        if (value.rho == updated.rho && value.emission == updated.emission) return false;
        value = updated;
        _fast->palette_dirty = true;
        return true;
    }

    std::uint64_t preview_gi_grid::visibility_build_count() const noexcept { return _fast ? _fast->builds : 0; }

    void preview_gi_grid::ingest(const diffuse_vertex &a, const diffuse_vertex &b, const diffuse_vertex &c,
                                 const vec &rho, const vec &emission_radiance, const std::uint64_t *material_id,
                                 const std::array<amal::vec2, 3> *uv, const diffuse_texture_material *maps)
    {
        const polygon tri{{(a.position - _origin) / _cell_size, (b.position - _origin) / _cell_size,
                           (c.position - _origin) / _cell_size},
                          3};
        const auto &p = tri.points;
        if (!finite(p[0]) || !finite(p[1]) || !finite(p[2])) return;
        vec normal = unit(amal::cross(p[1] - p[0], p[2] - p[0]));
        if (amal::dot(normal, normal) == 0) return;
        if (amal::dot(normal, a.normal + b.normal + c.normal) < 0) normal = -normal;
        unsigned axis = 0;
        for (unsigned i = 1; i < 3; ++i)
            if (std::abs(normal[i]) > std::abs(normal[axis])) axis = i;
        const unsigned face = 2 * axis + (normal[axis] < 0);
        const vec color = diffuse_color(rho);
        const vec emission = emitted_color(emission_radiance);
        fast_geometry::material *tracked = nullptr;
        if (_fast && material_id)
        {
            tracked = &_fast->materials[*material_id];
            tracked->value = {color, emission};
            _fast->palette_dirty = true;
        }
        const bool emits = _fast && !tracked && peak(emission) > 0;
        if (_fast)
        {
            if (emits && _fast->emission.empty()) _fast->emission.resize(6 * _surfaces.size(), vec{0});
            _fast->tree.reset();
            _fast->visibility.clear();
            _fast->direct.clear();
            const vec ab = p[1] - p[0], ac = p[2] - p[0];
            _fast->triangles.push_back({p[0], ab, ac, normal, 0.5f * amal::length(amal::cross(ab, ac))});
        }
        // Map a clipped point back to the authored tex_coord triangle using its largest projected area.
        const unsigned x = (axis + 1) % 3, y = (axis + 2) % 3;
        amal::vec2 grad_x{0}, grad_y{0};
        if (maps)
        {
            const vec e1 = p[1] - p[0], e2 = p[2] - p[0];
            const auto t1 = (*uv)[1] - (*uv)[0], t2 = (*uv)[2] - (*uv)[0];
            const float det = e1[x] * e2[y] - e2[x] * e1[y];
            grad_x = (t1 * e2[y] - t2 * e1[y]) / det;
            grad_y = (t2 * e1[x] - t1 * e2[x]) / det;
        }
        auto texcoord = [&](vec q) { return (*uv)[0] + grad_x * (q[x] - p[0][x]) + grad_y * (q[y] - p[0][y]); };
        auto accumulate = [&](cell_index cell, const polygon &part) {
            auto &bin = _surfaces[index(cell)][face];
            for (unsigned i = 2; i < part.count; ++i)
            {
                const vec u = part.points[0], v = part.points[i - 1], w = part.points[i];
                const float area = 0.5f * amal::length(amal::cross(v - u, w - u));
                if (!(area > 0)) continue;
                bin.area += area;
                bin.position += (u + v + w) * (area / 3.0f);
                bin.normal += normal * area;
                if (maps)
                {
                    const auto a = texcoord(u), b = texcoord(v), c = texcoord(w);
                    const auto span = (amal::max(a, amal::max(b, c)) - amal::min(a, amal::min(b, c))) * 0.5f;
                    // Three interior area samples with prefiltered footprints approximate the
                    // product of albedo and dielectric weight, including high-frequency tiling.
                    const auto center = (a + b + c) / 3.f;
                    for (const auto corner : {a, b, c})
                    {
                        const auto st = (corner + center) * .5f;
                        const vec base = maps->albedo_map ? maps->albedo_map->sample(st, span, true) : vec{1};
                        const float metal = maps->metallic_roughness_map
                                                ? maps->metallic_roughness_map->sample(st, span, false).z
                                                : 1.f;
                        bin.reflectance +=
                            diffuse_reflectance(maps->base_color * base, maps->metallic * metal) * (area / 3.f);
                        if (emits)
                        {
                            const vec radiance = maps->emission_map ? maps->emission_map->sample(st, span, true) : vec{1};
                            _fast->emission[6 * index(cell) + face] +=
                                emitted_color(emission * radiance) * (area / 3.f);
                        }
                    }
                    continue;
                }
                if (tracked) tracked->area[6 * index(cell) + face] += area;
                else bin.reflectance += color * area;
                if (emits) _fast->emission[6 * index(cell) + face] += emission * area;
            }
        };
        const auto in_grid = [this](vec v) {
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
        visit_slices(tri, 0, _dims[0], [&](int x, const polygon &column) {
            visit_slices(column, 1, _dims[1], [&](int y, const polygon &row) {
                visit_slices(row, 2, _dims[2], [&](int z, const polygon &piece) { accumulate({x, y, z}, piece); });
            });
        });
    }

    bool preview_gi_grid::occluded(vec start, vec end) const
    {
        cell_index p = voxel(start), goal = voxel(end), step{};
        const vec delta = end - start;
        vec next{inf}, increment{inf};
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
        bake(lights, nullptr, nullptr);
    }

    void preview_gi_grid::bake(std::span<const diffuse_light> lights, diffuse_bake_observer observer, void *context)
    {
        const bool new_geometry = _fast && !_fast->tree;
        if (new_geometry)
        {
            if (observer) observer(diffuse_bake_stage::building_bvh, context);
            _fast->tree.emplace(_fast->triangles);
            ++_fast->builds;
            _fast->receiver_points.resize(_surfaces.size());
            _fast->donor_points.resize(_surfaces.size() * 6);
        }
        if (observer) observer(diffuse_bake_stage::indirect_lighting, context);
        if (_fast) _fast->update_palette();
        // Surface cells carry two ambient cubes at the area-weighted surface centroid.
        // Integrating on each side preserves thin opaque sheets during interpolation.
        struct plane
        {
            vec normal;
            float offset;
        };
        struct sheet
        {
            vec point, normal;
        };
        std::vector<sheet> sheets(_surfaces.size());
        std::vector<plane> planes;
        std::vector<size_t> starts(_surfaces.size() + 1);
        _field.assign(_surfaces.size() * 6, amal::vec4{0});
        for (size_t i = 0; i < _surfaces.size(); ++i)
        {
            starts[i] = planes.size();
            const auto &bins = _surfaces[i];
            const auto largest = std::max_element(bins.begin(), bins.end(),
                                                  [](const surface &a, const surface &b) { return a.area < b.area; });
            if (!(_occupied[i] = largest->area > 0)) continue;
            struct sheet sheet{vec{0}, vec{0}};
            const vec direction = unit(largest->normal);
            float area = 0;
            for (const auto &bin : bins)
            {
                if (!(bin.area > 0)) continue;
                const vec n = unit(bin.normal), point = bin.position / bin.area;
                if (!_fast) planes.push_back({n, amal::dot(n, point)});
                if (new_geometry)
                {
                    const vec lo{float(i % _dims[0]), float(i / _dims[0] % _dims[1]), float(i / (_dims[0] * _dims[1]))};
                    const vec p = amal::clamp(point, lo + vec{.0001f}, lo + vec{.9999f});
                    _fast->donor_points[6 * i + size_t(&bin - bins.data())] = _fast->tree->surface_point(p, n);
                }
                sheet.point += bin.position;
                sheet.normal += amal::dot(n, direction) < 0 ? -bin.normal : bin.normal;
                area += bin.area;
            }
            sheet.point /= area;
            sheet.normal = unit(sheet.normal);
            if (new_geometry) _fast->receiver_points[i] = _fast->tree->surface_point(sheet.point, sheet.normal);
            if (_fast) sheet.point = _fast->receiver_points[i];
            sheets[i] = sheet;
            const size_t back = _field.size();
            _field.resize(back + 6, amal::vec4{0});
            auto *front = _field.data() + i * 6;
            front[0].w = float(back + 2);
            for (unsigned k = 0; k < 3; ++k) front[1 + k].w = sheet.normal[k];
            front[4].w = amal::dot(sheet.normal, sheet.point);
        }
        starts.back() = planes.size();
        const bool has_emission = _fast && !_fast->emission.empty();
        if (lights.empty() && !has_emission && !(_fast && _fast->palette_emits)) return;

        // A conservative solid-voxel test self-shadows a curved receiver or a donor
        // viewed at grazing angles. Intersect local surface planes only over the
        // segment inside each crossed cell. End cells contain the ray's endpoints.
        auto blocked = [&](vec from, vec to) {
            if (_fast) return _fast->blocked(from, to);
            cell_index p = voxel(from), goal = voxel(to), step{};
            const vec d = to - from;
            vec next{inf}, increment{inf};
            for (unsigned k = 0; k < 3; ++k)
                if (d[k] != 0)
                {
                    step[k] = d[k] > 0 ? 1 : -1;
                    next[k] = (float(p[k] + (step[k] > 0)) - from[k]) / d[k];
                    increment[k] = 1.f / std::abs(d[k]);
                }
            while (p != goal)
            {
                const unsigned axis = next.x <= next.y && next.x <= next.z ? 0 : (next.y <= next.z ? 1 : 2);
                const float enter = next[axis];
                if (enter >= 1) break;
                p[axis] += step[axis];
                next[axis] += increment[axis];
                if (p == goal || !inside(p)) break;
                const size_t id = index(p);
                if (!_occupied[id]) continue;
                const float leave = std::min({next.x, next.y, next.z, 1.f});
                for (size_t j = starts[id]; j < starts[id + 1]; ++j)
                {
                    const auto &plane = planes[j];
                    const float velocity = amal::dot(d, plane.normal);
                    if (std::abs(velocity) < 1e-7f) continue;
                    const float t = (plane.offset - amal::dot(from, plane.normal)) / velocity;
                    if (t >= enter - 1e-6f && t <= leave + 1e-6f) return true;
                }
            }
            return false;
        };
        if (_fast)
        {
            // Bound cache memory independently of the number of scene lights.
            _fast->direct.resize(std::min<size_t>(lights.size(), 32));
            for (size_t i = 0; i < _fast->direct.size(); ++i) _fast->direct[i].prepare(lights[i]);
        }
        auto illuminance = [&](const patch &patch, const diffuse_light &light, bool shadows) {
            if (!light.distant && (light.shape != diffuse_light_shape::point || light.ies_profile || light.range > 0.f))
            {
                return detail::extended_illuminance(
                    light, _origin + patch.p * _cell_size, patch.normal, shadows,
                    [&](vec delta_m) { return !blocked(patch.visibility_origin, patch.p + delta_m / _cell_size); });
            }
            const vec delta = light.distant ? light.position_or_direction
                                          : light.position_or_direction - (_origin + patch.p * _cell_size);
            const float d2 = amal::dot(delta, delta);
            if (!(d2 > 1e-14f) || !std::isfinite(d2)) return 0.f;
            const vec l = delta / std::sqrt(d2);
            const float cosine = amal::dot(l, patch.normal);
            if (cosine <= 0) return 0.f;
            // The shadow ray cannot encounter scene geometry outside the grid.
            const float reach = std::min(std::sqrt(d2) / _cell_size, 2.0f * (max_axis_cells + 4));
            const vec end = patch.p + l * (light.distant ? 2.0f * (max_axis_cells + 4) : reach);
            if (shadows && blocked(patch.visibility_origin, end)) return 0.f;
            return cosine / (light.distant ? 1.0f : d2);
        };
        auto illuminate = [&](const patch &patch, bool shadows) {
            vec sum{0.0f};
            for (size_t i = 0; i < lights.size(); ++i)
            {
                const auto &light = lights[i];
                float lux;
                if (shadows && _fast && i < _fast->direct.size())
                {
                    auto &cache = _fast->direct[i].lux;
                    auto it = cache.find(patch.id);
                    if (it == cache.end()) it = cache.emplace(patch.id, illuminance(patch, light, true)).first;
                    lux = it->second;
                }
                else lux = illuminance(patch, light, shadows);
                sum += light.intensity * lux;
            }
            // Lambertian emission L contributes exitance pi*L. The transport kernel
            // divides by pi for both reflected and self-emitted diffuse power.
            return sum * patch.rho + std::numbers::pi_v<float> * patch.emission;
        };
        std::vector<patch> candidates;
        double flux = 0;
        for (size_t i = 0; i < _surfaces.size(); ++i)
        {
            const vec lo{float(i % _dims[0]), float(i / _dims[0] % _dims[1]), float(i / (_dims[0] * _dims[1]))};
            for (const auto &s : _surfaces[i])
            {
                if (!(s.area > 0)) continue;
                struct patch patch{};
                patch.p = amal::max(lo + vec{0.0001f}, amal::min(lo + vec{0.9999f}, s.position / s.area));
                patch.normal = unit(s.normal);
                patch.rho = s.reflectance / s.area;
                patch.area = s.area;
                patch.id = 6 * i + size_t(&s - _surfaces[i].data());
                patch.emission = has_emission ? _fast->emission[patch.id] / s.area : vec{0};
                if (_fast && !_fast->bin_colors.empty())
                {
                    if (auto it = _fast->bin_colors.find(patch.id); it != _fast->bin_colors.end())
                    {
                        patch.rho += it->second.rho / s.area;
                        patch.emission += it->second.emission / s.area;
                    }
                }
                if ((lights.empty() || !(peak(patch.rho) > 0)) && !(peak(patch.emission) > 0)) continue;
                if (_fast) patch.p = _fast->donor_points[patch.id];
                patch.visibility_origin = patch.p;
                patch.exitance = illuminate(patch, false);
                const float brightness = peak(patch.exitance);
                if (!(brightness > 0) || !std::isfinite(brightness)) continue;
                flux += double(brightness) * patch.area;
                patch.accumulated_flux = flux;
                candidates.push_back(patch);
            }
        }
        const unsigned sample_limit = _fast ? 320u : max_donors;
        std::vector<patch> donors;
        for (size_t i = 0; i < std::min<size_t>(candidates.size(), sample_limit); ++i)
        {
            struct patch patch;
            if (candidates.size() <= sample_limit) patch = candidates[i];
            else
            {
                const double slice = flux / sample_limit;
                const auto selected = std::lower_bound(candidates.begin(), candidates.end(), (i + 0.5) * slice,
                                                       [](const struct patch &p, double f) { return p.accumulated_flux < f; });
                patch = *selected;
                // A bright patch may occupy several importance strata. Keep its combined
                // solid angle and trace visibility only once.
                const size_t first = i;
                while (i + 1 < sample_limit && (i + 1.5) * slice <= selected->accumulated_flux) ++i;
                patch.area = float((i - first + 1) * slice / peak(patch.exitance));
            }
            patch.exitance = illuminate(patch, true);
            if (peak(patch.exitance) > 0) donors.push_back(patch);
        }

        if (_fast)
        {
            ++_fast->solve;
            auto &history = _fast->visibility;
            for (auto &patch : donors)
            {
                auto &entry = history[patch.id];
                entry.last_used = _fast->solve;
                if (entry.samples.empty()) entry.samples.resize(_surfaces.size());
                patch.visibility = entry.samples.data();
            }
            if (history.size() > 2 * sample_limit)
            {
                std::vector<std::pair<size_t, size_t>> ages;
                for (const auto &[id, entry] : history)
                    if (entry.last_used != _fast->solve) ages.emplace_back(entry.last_used, id);
                std::sort(ages.begin(), ages.end());
                const size_t excess = history.size() - 2 * sample_limit;
                for (size_t i = 0; i < excess; ++i) history.erase(ages[i].second);
            }
        }
        auto integrate = [&](size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i)
            {
                std::array<vec, 2> exact{vec{0}, vec{0}};
                const bool occupied = _occupied[i];
                const vec center = occupied ? sheets[i].point
                                          : vec{float(i % _dims[0]), float(i / _dims[0] % _dims[1]),
                                              float(i / (_dims[0] * _dims[1]))} +
                                                vec{0.5f};
                for (const auto &patch : donors)
                {
                    const vec delta = patch.p - center;
                    const float d2 = amal::dot(delta, delta);
                    if (d2 < 1e-8f) continue;
                    const vec l = delta / std::sqrt(d2);
                    const float cosine = -amal::dot(l, patch.normal);
                    if (cosine <= 0) continue;
                    if (patch.visibility)
                    {
                        auto &known = patch.visibility[i];
                        if (!known) known = blocked(center, patch.visibility_origin) ? 2 : 1;
                        if (known == 2) continue;
                    }
                    else if (blocked(center, patch.visibility_origin)) continue;
                    const vec energy =
                        patch.exitance * (cosine * patch.area / (std::numbers::pi_v<float> * d2 + patch.area));
                    const float incidence = occupied ? amal::dot(l, sheets[i].normal) : 0;
                    if (_fast && occupied) exact[incidence < 0] += energy * std::abs(incidence);
                    const size_t first = incidence < 0 ? size_t(_field[6 * i].w) - 2 : 6 * i;
                    for (unsigned k = 0; k < 3; ++k)
                        _field[first + 2 * k + (l[k] < 0)] += amal::vec4{energy * std::abs(l[k]), 0.0f};
                }
                // Fit the ambient cube to the integrated cosine on the actual receiver.
                // Bound the correction shared by all lobes of the same hemisphere.
                if (_fast && occupied)
                    for (unsigned side = 0; side < 2; ++side)
                    {
                        const size_t first = side ? size_t(_field[6 * i].w) - 2 : 6 * i;
                        const vec n = side ? -sheets[i].normal : sheets[i].normal;
                        vec approx{0};
                        for (unsigned k = 0; k < 3; ++k)
                            approx += vec(_field[first + 2 * k + (n[k] < 0)]) * (n[k] * n[k]);
                        for (unsigned k = 0; k < 3; ++k)
                            if (approx[k] > 1e-8f)
                            {
                                const float scale = std::clamp(exact[side][k] / approx[k], 0.25f, 4.f);
                                for (unsigned axis = 0; axis < 6; ++axis) _field[first + axis][k] *= scale;
                            }
                    }
            }
        };
        if (_fast && _surfaces.size() >= 1024 && !donors.empty())
        {
            const size_t count = _surfaces.size();
            // Visibility misses and occupied probes vary by region. Distribute short
            // contiguous runs so a single expensive slab cannot hold up the bake.
            constexpr size_t batch = 64;
            constexpr unsigned max_workers = 8;
            // Leave headroom for the editor and avoid extra launches for small grids.
            const unsigned limit = count < 4096 ? 4u : max_workers;
            const unsigned workers = std::clamp(std::thread::hardware_concurrency() / 2, 1u, limit);
            std::atomic<size_t> next{0};
            auto work = [&] {
                for (;;)
                {
                    const size_t first = next.fetch_add(batch, std::memory_order_relaxed);
                    if (first >= count) break;
                    integrate(first, std::min(first + batch, count));
                }
            };
            std::array<std::future<void>, max_workers - 1> jobs;
            for (unsigned i = 1; i < workers; ++i) jobs[i - 1] = std::async(std::launch::async, work);
            work();
            for (unsigned i = 1; i < workers; ++i) jobs[i - 1].get();
        }
        else integrate(0, _surfaces.size());
    }

    vec preview_gi_grid::sample(vec position, vec normal) const { return sample(position, normal, normal); }

    vec preview_gi_grid::sample(vec position, vec geometric_normal, vec shading_normal) const
    {
        const vec p = (position - _origin) / _cell_size, side = unit(geometric_normal), n = unit(shading_normal);
        if (!finite(p) || p.x < 0 || p.y < 0 || p.z < 0 || p.x >= _dims[0] || p.y >= _dims[1] || p.z >= _dims[2] ||
            amal::dot(n, n) == 0 || amal::dot(side, side) == 0)
            return vec{0};
        const bool surface = _field[6 * index(voxel(p))].w >= 2;
        const vec lookup = p + side * (surface ? 0.0f : 0.65f) - vec{0.5f};
        const cell_index base = voxel(lookup);
        const vec f = lookup - coordinates(base);
        vec result{0};
        float sum = 0;
        for (int z = 0; z <= 1; ++z)
            for (int y = 0; y <= 1; ++y)
                for (int x = 0; x <= 1; ++x)
                {
                    const cell_index q{base[0] + x, base[1] + y, base[2] + z};
                    if (!inside(q)) continue;
                    const auto *v = &_field[6 * index(q)];
                    const vec center = coordinates(q) + vec{0.5f};
                    float support = 1;
                    if (v[0].w >= 2)
                    {
                        const vec plane{v[1].w, v[2].w, v[3].w};
                        const float alignment = amal::dot(plane, side);
                        const float distance = amal::dot(plane, p) - v[4].w;
                        const bool front = surface ? alignment >= 0 : distance >= 0;
                        if (surface) support = std::abs(alignment);
                        if (!front) v = _field.data() + size_t(v[0].w) - 2;
                    }
                    else if (v[0].w != 0) continue;
                    else if (surface) support = std::clamp(4.f * amal::dot(side, center - p), 0.f, 1.f);
                    if (!surface && occluded(p, center)) continue;
                    const float w = support * (x ? f.x : 1 - f.x) * (y ? f.y : 1 - f.y) * (z ? f.z : 1 - f.z);
                    for (unsigned k = 0; k < 3; ++k) result += vec(v[2 * k + (n[k] < 0)]) * (w * n[k] * n[k]);
                    sum += w;
                }
        return sum > 0 ? result / sum : vec{0};
    }
} // namespace agrb
