#pragma once

#include <agrb/diffuse_bounce.hpp>
#include <vulkan/vulkan_core.h>

namespace agrb
{
    // A bounded CPU copy for integrating indirect light over a surface footprint.
    // RGBA8 retains both the sRGB color interpretation and the linear data interpretation.
    class AGRB_EXPORT diffuse_texture
    {
    public:
        diffuse_texture(const void *rgba, unsigned width, unsigned height, VkFormat format);
        bool empty() const { return _levels.empty(); }
        amal::vec3 sample(amal::vec2 uv, amal::vec2 footprint, bool color) const;

    private:
        struct level
        {
            unsigned width, height;
            std::vector<amal::vec3> linear, srgb;
            amal::vec3 bilinear(amal::vec2 uv, bool color) const;
        };
        std::vector<level> _levels;
    };

    struct diffuse_texture_material
    {
        amal::vec3 base_color{1}, emission_radiance{0};
        float metallic = 0;
        const diffuse_texture *albedo_map = nullptr, *metallic_roughness_map = nullptr, *emission_map = nullptr;
    };
} // namespace agrb
