#pragma once

#include <agrb/diffuse_texture.hpp>
#include <cstdint>
#include <memory>

namespace agrb
{
    enum class diffuse_gi_quality
    {
        preview,
        fast
    };

    enum class diffuse_bake_stage { building_bvh, indirect_lighting };
    using diffuse_bake_observer = void (*)(diffuse_bake_stage, void *) noexcept;

    // Streaming single-bounce irradiance field. Use the same world-space metre bounds
    // and transforms for all triangles and sampling. Each occupied voxel represents
    // an opaque barrier, including black and metallic geometry.
    class AGRB_EXPORT preview_gi_grid
    {
    public:
        static constexpr unsigned max_axis_cells = 24;
        static constexpr unsigned max_lights = 18;
        static constexpr size_t max_values(unsigned resolution)
        {
            const size_t n = size_t(resolution) + 3;
            return 12 * n * n * n;
        }
        preview_gi_grid(amal::vec3 minimum, amal::vec3 maximum, unsigned longest_axis_cells = 16);
        // Fast retains the triangles and a BVH for exact visibility between cached surface samples.
        preview_gi_grid(amal::vec3 minimum, amal::vec3 maximum, unsigned longest_axis_cells,
                        diffuse_gi_quality quality);
        preview_gi_grid(const preview_gi_grid &);
        preview_gi_grid &operator=(const preview_gi_grid &);
        ~preview_gi_grid();
        preview_gi_grid(preview_gi_grid &&) noexcept;
        preview_gi_grid &operator=(preview_gi_grid &&) noexcept;
        void add_triangle(const diffuse_vertex &a, const diffuse_vertex &b, const diffuse_vertex &c,
                          const amal::vec3 &reflectance);
        // One-sided linear emitted radiance, independent of reflectance. Supported by Fast GI.
        void add_triangle(const diffuse_vertex &a, const diffuse_vertex &b, const diffuse_vertex &c,
                          const amal::vec3 &reflectance, const amal::vec3 &emission_radiance);
        // A stable material ID allows later Fast GI recoloring at fixed geometry.
        void add_triangle(const diffuse_vertex &a, const diffuse_vertex &b, const diffuse_vertex &c,
                          const amal::vec3 &reflectance, const amal::vec3 &emission_radiance,
                          std::uint64_t material_id);
        // Samples each clipped surface patch during ingestion; no texture is retained by the grid.
        void add_textured_triangle(const diffuse_vertex &a, const diffuse_vertex &b, const diffuse_vertex &c,
                                   const std::array<amal::vec2, 3> &uv, const diffuse_texture_material &material);
        // Returns true when a registered material changed. Call bake() to publish the new field.
        bool set_material(std::uint64_t material_id, const amal::vec3 &reflectance,
                          const amal::vec3 &emission_radiance);
        std::uint64_t visibility_build_count() const noexcept;
        void bake(std::span<const diffuse_light> lights);
        // Called on the baking thread at stage boundaries; context only needs to outlive this call.
        void bake(std::span<const diffuse_light> lights, diffuse_bake_observer observer, void *context);
        amal::vec3 sample(amal::vec3 position, amal::vec3 normal) const;

        // Geometry chooses the visible side of the surface; shading controls the irradiance lobes.
        amal::vec3 sample(amal::vec3 position, amal::vec3 geometric_normal, amal::vec3 shading_normal) const;

        amal::vec3 origin() const { return _origin; }
        float cell_size() const { return _cell_size; }
        const std::array<unsigned, 3> &dimensions() const { return _dims; }
        // x-fastest cells; six vec4 in +X,-X,+Y,-Y,+Z,-Z order. RGB is incoming
        // irradiance. Empty cells have w=0; occupied cells store their plane and
        // a reference to a second, opposite-side ambient cube in their six w channels.
        const std::vector<amal::vec4> &data() const { return _field; }

    private:
        void ingest(const diffuse_vertex &a, const diffuse_vertex &b, const diffuse_vertex &c,
                    const amal::vec3 &reflectance, const amal::vec3 &emission_radiance,
                    const std::uint64_t *material_id, const std::array<amal::vec2, 3> *uv = nullptr,
                    const diffuse_texture_material *maps = nullptr);
        struct fast_geometry;
        std::unique_ptr<fast_geometry> _fast;
        struct surface
        {
            amal::vec3 position{}, normal{}, reflectance{};
            float area = 0;
        };
        using cell = std::array<int, 3>;
        std::size_t index(cell p) const;
        bool inside(cell p) const;
        bool occluded(amal::vec3 from_cell, amal::vec3 to_cell) const;
        amal::vec3 _origin;
        float _cell_size;
        std::array<unsigned, 3> _dims;
        std::vector<std::array<surface, 6>> _surfaces;
        std::vector<unsigned char> _occupied;
        std::vector<amal::vec4> _field;
    };
} // namespace agrb
