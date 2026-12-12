#pragma once

/****************************************************
 *  Helper device functions
 *****************************************************/

#include <acul/algorithm.hpp>
#include <acul/functional/unique_function.hpp>
#include <acul/pair.hpp>
#include "exec.hpp"

namespace agrb
{
    inline void copy_buffer_to_image(single_time_exec &exec, vk::Buffer buffer, vk::Image image, u32 layer_count,
                                     vk::Extent3D image_extent, vk::Offset3D image_offset = {0, 0, 0})
    {
        vk::BufferImageCopy region{};
        region.setBufferOffset(0)
            .setBufferRowLength(0)
            .setBufferImageHeight(0)
            .setImageSubresource({vk::ImageAspectFlagBits::eColor, 0, 0, layer_count})
            .setImageOffset(image_offset)
            .setImageExtent(image_extent);
        exec.command_buffer.copyBufferToImage(buffer, image, vk::ImageLayout::eTransferDstOptimal, 1, &region,
                                              exec.loader);
    }

    inline vk::Result copy_buffer_to_image(device &device, vk::Buffer buffer, vk::Image image, u32 layer_count,
                                           vk::Extent3D image_extent, vk::Offset3D offset = {0, 0, 0})
    {
        single_time_exec exec{device};
        copy_buffer_to_image(exec, buffer, image, layer_count, image_extent, offset);
        return exec.end();
    }

    /// @brief Transit image layout from one layout to another one using pipeline memory barrier
    /// @param device Device
    /// @param image Image
    /// @param old_layout Current layout
    /// @param new_layout New layout
    /// @param mip_levels Image mip level
    AGRB_EXPORT void transition_image_layout(single_time_exec &exec, vk::Image image, vk::ImageLayout old_layout,
                                            vk::ImageLayout new_layout, u32 mip_levels);
    AGRB_EXPORT void transition_image_layout(single_time_exec &exec, vk::Image image, vk::ImageLayout old_layout,
                                             vk::ImageLayout new_layout, u32 mip_levels, u32 layers);

    inline vk::Result transition_image_layout(device &device, vk::Image image, vk::ImageLayout old_layout,
                                              vk::ImageLayout new_layout, u32 mip_levels)
    {
        single_time_exec exec{device};
        transition_image_layout(exec, image, old_layout, new_layout, mip_levels);
        return exec.end();
    }

    /// @brief Copy image to vk buffer
    /// @param device Device
    /// @param buffer Source buffer
    /// @param image Destination image
    /// @param dimensions Image dimensions
    /// @param layer_count Layer count
    /// @param offset Offset
    inline void copy_image_to_buffer(device &device, vk::Buffer buffer, vk::Image image, vk::Extent2D dimensions,
                                     u32 layerCount, vk::Offset2D offset = {0, 0})
    {
        single_time_exec info{device};
        vk::BufferImageCopy region{};
        region.setBufferOffset(0)
            .setBufferRowLength(0)
            .setBufferImageHeight(0)
            .setImageSubresource({vk::ImageAspectFlagBits::eColor, 0, 0, layerCount})
            .setImageOffset({offset.x, offset.y, 0})
            .setImageExtent({dimensions.width, dimensions.height, 1});
        info.command_buffer.copyImageToBuffer(image, vk::ImageLayout::eTransferSrcOptimal, buffer, 1, &region,
                                              info.loader);
        info.end();
    }

    /**
     * @brief Allocates a Vulkan image and binds it to a VMA allocation.
     *
     * @param image_info Image creation info.
     * @param image Allocated image.
     * @param allocated Allocation created by VMA.
     * @param allocator VMA allocator.
     * @param alloc_info Allocation info.
     *
     * @return true if image allocation succeeded, false otherwise.
     */
    inline bool create_image(const vk::ImageCreateInfo &image_info, vk::Image &image, VmaAllocation &allocation,
                             VmaAllocator &allocator, VmaAllocationCreateInfo alloc_info)
    {
        return vmaCreateImage(allocator, reinterpret_cast<const VkImageCreateInfo *>(&image_info), &alloc_info,
                              reinterpret_cast<VkImage *>(&image), &allocation, nullptr) == VK_SUCCESS;
    }

    /**
     * @brief Clamp a 2D rectangle to fit within a given 2D extent.
     *
     * @param r The rectangle to clamp.
     * @param e The extent to clamp to.
     *
     * @return A new rectangle that is clamped to fit within the given extent.
     */
    inline vk::Rect2D clamp_rect_to_extent(vk::Rect2D r, vk::Extent2D e)
    {
        i32 x0 = acul::max(0, r.offset.x);
        i32 y0 = acul::max(0, r.offset.y);

        i32 x1 = acul::min<i32>((i32)e.width, r.offset.x + (i32)r.extent.width);
        i32 y1 = acul::min<i32>((i32)e.height, r.offset.y + (i32)r.extent.height);

        u32 w = (x1 > x0) ? (u32)(x1 - x0) : 0u;
        u32 h = (y1 > y0) ? (u32)(y1 - y0) : 0u;

        return vk::Rect2D{vk::Offset2D{x0, y0}, vk::Extent2D{w, h}};
    }
} // namespace agrb
