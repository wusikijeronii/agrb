#pragma once

#include <acul/utility.hpp>
#include "utils/exec.hpp"
#include <span>

namespace agrb
{
    struct texture
    {
        vk::Image image;
        vk::ImageView image_view;
        vk::Sampler sampler;
        VmaAllocation allocation{};
        vk::Format format;
        vk::DeviceSize size;
        vk::Extent3D image_extent;
        u32 array_layers = 1;
        u32 mip_levels = 1;
        bool mutable_format = false;
    };

    inline void swap(texture &a, texture &b)
    {
        acul::swap(a.image, b.image);
        acul::swap(a.image_view, b.image_view);
        acul::swap(a.sampler, b.sampler);
        acul::swap(a.allocation, b.allocation);
        acul::swap(a.mip_levels, b.mip_levels);
        acul::swap(a.format, b.format);
        acul::swap(a.array_layers, b.array_layers);
        acul::swap(a.mutable_format, b.mutable_format);
        acul::swap(a.size, b.size);
        acul::swap(a.image_extent, b.image_extent);
    }

    AGRB_EXPORT VmaMemoryUsage get_texture_memory_usage(vk::ImageCreateInfo image_info, device &device,
                                                        vk::PhysicalDeviceMemoryProperties memory_properties);
    AGRB_EXPORT bool create_texture_image_info(texture &texture, const vk::Buffer &buffer, device &device);
    // Make an additional sampling view for a compatible RGBA8 format. For mipmapped inputs,
    // the returned texture owns a separately filtered mip chain. Destroy it with destroy_texture().
    AGRB_EXPORT bool create_rgba8_sampling_variant(const texture &source, texture &out, vk::Format format, device &device);
    AGRB_EXPORT void generate_texture_mipmaps(single_time_exec &exec, texture &texture);
    AGRB_EXPORT bool allocate_texture(texture &texture, vk::ImageViewType image_type, void *pixels, device &device);
    // Upload authored levels, largest first. Cubes contain six Vulkan-order faces per level.
    // Supported formats are RGBA8 UNORM/sRGB and RG/RGBA half-float.
    AGRB_EXPORT bool allocate_texture_mip_chain(texture &out, vk::Extent2D extent, u32 levels, vk::Format format,
                                                std::span<const char> pixels, vk::ImageViewType view_type,
                                                device &device);
    AGRB_EXPORT bool upload_texture_subimage(texture &texture, void *pixels, vk::DeviceSize size, vk::Extent3D extent,
                                             vk::Offset3D offset, device &device);

    inline void destroy_texture(texture &texture, device &device)
    {
        if (texture.sampler) device.vk_device.destroySampler(texture.sampler, nullptr, device.loader);
        if (texture.image_view) device.vk_device.destroyImageView(texture.image_view, nullptr, device.loader);
        if (texture.image) vmaDestroyImage(device.allocator, texture.image, texture.allocation);
    }
} // namespace agrb
