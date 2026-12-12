#include <acul/algorithm.hpp>
#include <acul/math/common.hpp>
#include <acul/math/exponential.hpp>
#include <agrb/texture.hpp>
#include <agrb/utils/buffer.hpp>
#include <agrb/utils/image.hpp>

namespace agrb
{
    bool create_texture_image_info(texture &texture, agrb::device &device, bool cube = false)
    {
        vk::ImageCreateInfo image_info{};
        if (cube) image_info.flags |= vk::ImageCreateFlagBits::eCubeCompatible;
        if (texture.mutable_format) image_info.flags |= vk::ImageCreateFlagBits::eMutableFormat;
        image_info.setImageType(vk::ImageType::e2D)
            .setFormat(texture.format)
            .setExtent(texture.image_extent)
            .setMipLevels(texture.mip_levels)
            .setArrayLayers(texture.array_layers)
            .setTiling(vk::ImageTiling::eOptimal)
            .setInitialLayout(vk::ImageLayout::eUndefined)
            .setUsage(vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst |
                      vk::ImageUsageFlagBits::eSampled)
            .setSamples(vk::SampleCountFlagBits::e1)
            .setSharingMode(vk::SharingMode::eExclusive);

        auto create_info =
            make_alloc_info(VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, {}, vk::MemoryPropertyFlagBits::eDeviceLocal, 0.5f);
        return create_image(image_info, texture.image, texture.allocation, device.allocator, create_info);
    }

    void generate_texture_mipmaps(agrb::single_time_exec &exec, texture &texture)
    {
        vk::ImageMemoryBarrier barrier{};
        barrier.setImage(texture.image)
            .setSubresourceRange({vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1})
            .setSrcQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
            .setDstQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED);

        vk::Extent3D mip_extent = texture.image_extent;
        const u32 layer_count = texture.array_layers;

        for (u32 i = 1; i < texture.mip_levels; ++i)
        {
            barrier.subresourceRange.setBaseMipLevel(i - 1).setLevelCount(1).setLayerCount(layer_count);
            barrier.setOldLayout(vk::ImageLayout::eTransferDstOptimal)
                .setNewLayout(vk::ImageLayout::eTransferSrcOptimal)
                .setSrcAccessMask(vk::AccessFlagBits::eTransferWrite)
                .setDstAccessMask(vk::AccessFlagBits::eTransferRead);

            exec.command_buffer.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                                                vk::PipelineStageFlagBits::eTransfer, {}, 0, nullptr, 0, nullptr, 1,
                                                &barrier, exec.loader);

            for (u32 layer = 0; layer < layer_count; ++layer)
            {
                vk::ImageBlit blit{};
                blit.setSrcOffsets(
                        {vk::Offset3D{0, 0, 0}, vk::Offset3D{int(mip_extent.width), int(mip_extent.height), 1}})
                    .setDstOffsets({vk::Offset3D{0, 0, 0}, vk::Offset3D{int(acul::max(mip_extent.width / 2u, 1u)),
                                                                        int(acul::max(mip_extent.height / 2u, 1u)), 1}})
                    .setSrcSubresource({vk::ImageAspectFlagBits::eColor, i - 1, layer, 1})
                    .setDstSubresource({vk::ImageAspectFlagBits::eColor, i, layer, 1});

                exec.command_buffer.blitImage(texture.image, vk::ImageLayout::eTransferSrcOptimal, texture.image,
                                              vk::ImageLayout::eTransferDstOptimal, 1, &blit, vk::Filter::eLinear,
                                              exec.loader);
            }

            // Transition previous mip to SHADER_READ
            barrier.setOldLayout(vk::ImageLayout::eTransferSrcOptimal)
                .setNewLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
                .setSrcAccessMask(vk::AccessFlagBits::eTransferRead)
                .setDstAccessMask(vk::AccessFlagBits::eShaderRead);

            exec.command_buffer.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                                                vk::PipelineStageFlagBits::eFragmentShader, {}, 0, nullptr, 0, nullptr,
                                                1, &barrier, exec.loader);

            mip_extent.width = acul::max(mip_extent.width / 2u, 1u);
            mip_extent.height = acul::max(mip_extent.height / 2u, 1u);
        }

        // Last mip level -> SHADER_READ
        barrier.subresourceRange.setBaseMipLevel(texture.mip_levels - 1).setLevelCount(1).setLayerCount(layer_count);
        barrier.setOldLayout(vk::ImageLayout::eTransferDstOptimal)
            .setNewLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
            .setSrcAccessMask(vk::AccessFlagBits::eTransferWrite)
            .setDstAccessMask(vk::AccessFlagBits::eShaderRead);

        exec.command_buffer.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                                            vk::PipelineStageFlagBits::eFragmentShader, {}, 0, nullptr, 0, nullptr, 1,
                                            &barrier, exec.loader);
    }

    inline u32 calc_mipmap_levels(const vk::Extent3D &extent)
    {
        const u32 max_dim = acul::max({extent.width, extent.height, extent.depth});
        return static_cast<u32>(acul::math::floor(acul::math::log2(max_dim))) + 1;
    }

    bool create_sampler(texture &texture, device &device)
    {
        vk::PhysicalDeviceProperties &properties = device.rd->get_device_properties();
        vk::SamplerCreateInfo sampler_create_info;
        sampler_create_info.setMagFilter(vk::Filter::eLinear)
            .setMinFilter(vk::Filter::eLinear)
            .setAddressModeU(vk::SamplerAddressMode::eRepeat)
            .setAddressModeV(vk::SamplerAddressMode::eRepeat)
            .setAddressModeW(vk::SamplerAddressMode::eRepeat)
            .setAnisotropyEnable(true)
            .setMaxAnisotropy(properties.limits.maxSamplerAnisotropy)
            .setBorderColor(vk::BorderColor::eIntOpaqueBlack)
            .setUnnormalizedCoordinates(false)
            .setCompareEnable(false)
            .setCompareOp(vk::CompareOp::eAlways)
            .setMipmapMode(vk::SamplerMipmapMode::eLinear)
            .setMipLodBias(0.0f)
            .setMinLod(0.0f)
            .setMaxLod(static_cast<f32>(texture.mip_levels));

        return device.vk_device.createSampler(&sampler_create_info, nullptr, &texture.sampler, device.loader) ==
               vk::Result::eSuccess;
    }

    bool allocate_texture(texture &texture, vk::ImageViewType image_type, void *pixels, device &device)
    {
        if (!pixels || !texture.array_layers) return false;
        const bool cube = image_type == vk::ImageViewType::eCube;
        if ((cube && (texture.array_layers != 6 || texture.image_extent.width != texture.image_extent.height)) ||
            (image_type == vk::ImageViewType::e2D && texture.array_layers != 1)) return false;
        texture.mip_levels = texture.mip_levels == 0 ? calc_mipmap_levels(texture.image_extent) : texture.mip_levels;

        if (!create_texture_image_info(texture, device, cube)) return false;

        gpu_upload_info upload_info;
        upload_info.allocation = texture.allocation;
        upload_info.data = pixels;
        upload_info.size = texture.size;
        upload_info.on_copy_staging = [&](single_time_exec &exec, buffer &staging) {
            if (!staging.vk_buffer) return;
            transition_image_layout(exec, texture.image, vk::ImageLayout::eUndefined,
                                    vk::ImageLayout::eTransferDstOptimal, texture.mip_levels, texture.array_layers);
            copy_buffer_to_image(exec, staging.vk_buffer, texture.image, texture.array_layers, texture.image_extent);
        };
        upload_info.on_upload = [&](single_time_exec &exec, bool) {
            if (texture.mip_levels > 1) generate_texture_mipmaps(exec, texture);
            else
                transition_image_layout(exec, texture.image, vk::ImageLayout::eTransferDstOptimal,
                                        vk::ImageLayout::eShaderReadOnlyOptimal, texture.mip_levels, texture.array_layers);
        };

        if (!move_data_to_gpu_buffer_staging(upload_info, device)) return false;

        vk::ImageViewCreateInfo image_view_create_info{};
        image_view_create_info.setImage(texture.image)
            .setViewType(image_type)
            .setFormat(texture.format)
            .setSubresourceRange({vk::ImageAspectFlagBits::eColor, 0, texture.mip_levels, 0, texture.array_layers});
        texture.image_view = device.vk_device.createImageView(image_view_create_info, nullptr, device.loader);

        if (!create_sampler(texture, device)) return false;
        return true;
    }

    bool allocate_texture_mip_chain(texture &out, vk::Extent2D extent, u32 levels, vk::Format format,
                                    std::span<const char> pixels, vk::ImageViewType view_type, device &device)
    {
        if (out.image || out.image_view || out.sampler || !extent.width || !extent.height || !levels) return false;
        const bool cube = view_type == vk::ImageViewType::eCube;
        if (cube ? extent.width != extent.height : view_type != vk::ImageViewType::e2D) return false;
        const u32 layers = cube ? 6 : 1;
        u32 bytes;
        switch (format)
        {
            case vk::Format::eR8G8B8A8Unorm:
            case vk::Format::eR8G8B8A8Srgb:
            case vk::Format::eR16G16Sfloat: bytes = 4; break;
            case vk::Format::eR16G16B16A16Sfloat: bytes = 8; break;
            default: return false;
        }
        if (!device.supports_linear_filter(format, device.loader)) return false;
        std::vector<vk::BufferImageCopy> copies;
        size_t offset = 0;
        auto size = extent;
        for (u32 mip = 0; mip < levels; ++mip)
        {
            const size_t count = static_cast<size_t>(size.width) * size.height;
            if (count > (pixels.size() - offset) / bytes / layers) return false;
            copies.emplace_back(offset, 0, 0, vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, mip, 0, layers},
                                vk::Offset3D{}, vk::Extent3D{size.width, size.height, 1});
            offset += count * bytes * layers;
            if (size.width == 1 && size.height == 1 && mip + 1 != levels) return false;
            size.width = std::max(size.width / 2, 1u);
            size.height = std::max(size.height / 2, 1u);
        }
        if (offset != pixels.size()) return false;
        texture result{};
        result.image_extent = vk::Extent3D{extent.width, extent.height, 1};
        result.array_layers = layers;
        result.format = format;
        result.mip_levels = levels;
        result.size = pixels.size();
        if (!create_texture_image_info(result, device, cube)) return false;

        gpu_upload_info upload{};
        upload.data = const_cast<char *>(pixels.data());
        upload.size = result.size;
        upload.allocation = result.allocation;
        upload.on_copy_staging = [&](single_time_exec &exec, buffer &staging) {
            transition_image_layout(exec, result.image, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal, levels, layers);
            exec.command_buffer.copyBufferToImage(staging.vk_buffer, result.image, vk::ImageLayout::eTransferDstOptimal,
                                                  copies, exec.loader);
            transition_image_layout(exec, result.image, vk::ImageLayout::eTransferDstOptimal,
                                    vk::ImageLayout::eShaderReadOnlyOptimal, levels, layers);
        };
        if (!move_data_to_gpu_buffer_staging(upload, device))
        {
            destroy_texture(result, device);
            return false;
        }
        vk::ImageViewCreateInfo info({}, result.image, view_type, format, {},
                                     {vk::ImageAspectFlagBits::eColor, 0, levels, 0, layers});
        vk::SamplerCreateInfo sampler;
        sampler.setMagFilter(vk::Filter::eLinear).setMinFilter(vk::Filter::eLinear)
            .setMipmapMode(vk::SamplerMipmapMode::eLinear).setMaxLod(static_cast<float>(levels - 1))
            .setAddressModeU(vk::SamplerAddressMode::eClampToEdge).setAddressModeV(vk::SamplerAddressMode::eClampToEdge)
            .setAddressModeW(vk::SamplerAddressMode::eClampToEdge);
        if (device.vk_device.createImageView(&info, nullptr, &result.image_view, device.loader) != vk::Result::eSuccess ||
            device.vk_device.createSampler(&sampler, nullptr, &result.sampler, device.loader) != vk::Result::eSuccess)
        {
            destroy_texture(result, device);
            return false;
        }
        out = result;
        return true;
    }

    bool create_rgba8_sampling_variant(const texture &source, texture &out, vk::Format format, device &device)
    {
        const bool compatible = (source.format == vk::Format::eR8G8B8A8Srgb && format == vk::Format::eR8G8B8A8Unorm) ||
                                (source.format == vk::Format::eR8G8B8A8Unorm && format == vk::Format::eR8G8B8A8Srgb);
        if (!compatible || source.array_layers != 1 || !source.image || out.image_view || out.image) return false;
        texture variant{};
        variant.format = format;
        variant.image_extent = source.image_extent;
        variant.mip_levels = source.mip_levels;
        variant.size = source.size;
        vk::Image image = source.image;
        if (source.mip_levels > 1 || !source.mutable_format)
        {
            if (!create_texture_image_info(variant, device)) return false;
            image = variant.image;
            single_time_exec exec(device);
            transition_image_layout(exec, source.image, vk::ImageLayout::eShaderReadOnlyOptimal,
                                    vk::ImageLayout::eTransferSrcOptimal, 1);
            transition_image_layout(exec, image, vk::ImageLayout::eUndefined,
                                    vk::ImageLayout::eTransferDstOptimal, variant.mip_levels);
            vk::ImageCopy region{};
            region.srcSubresource = region.dstSubresource = vk::ImageSubresourceLayers(vk::ImageAspectFlagBits::eColor, 0, 0, 1);
            region.extent = source.image_extent;
            exec.command_buffer.copyImage(source.image, vk::ImageLayout::eTransferSrcOptimal, image,
                                          vk::ImageLayout::eTransferDstOptimal, 1, &region, exec.loader);
            transition_image_layout(exec, source.image, vk::ImageLayout::eTransferSrcOptimal,
                                    vk::ImageLayout::eShaderReadOnlyOptimal, 1);
            generate_texture_mipmaps(exec, variant);
            if (exec.end() != vk::Result::eSuccess)
            {
                destroy_texture(variant, device);
                return false;
            }
        }
        vk::ImageViewCreateInfo info({}, image, vk::ImageViewType::e2D, format, {},
                                     {vk::ImageAspectFlagBits::eColor, 0, variant.mip_levels, 0, 1});
        if (device.vk_device.createImageView(&info, nullptr, &variant.image_view, device.loader) != vk::Result::eSuccess)
        {
            destroy_texture(variant, device);
            return false;
        }
        out = variant;
        return true;
    }

    bool upload_texture_subimage(texture &texture, void *pixels, vk::DeviceSize size, vk::Extent3D extent,
                                 vk::Offset3D offset, device &device)
    {
        if (!pixels || size == 0) return false;

        gpu_upload_info upload_info;
        upload_info.data = pixels;
        upload_info.size = size;
        upload_info.on_copy_staging = [extent, offset, &texture](single_time_exec &exec, buffer &staging) {
            transition_image_layout(exec, texture.image, vk::ImageLayout::eShaderReadOnlyOptimal,
                                    vk::ImageLayout::eTransferDstOptimal, 1);
            copy_buffer_to_image(exec, staging.vk_buffer, texture.image, 1, extent, offset);
        };
        upload_info.on_upload = [&texture](single_time_exec &exec, bool) {
            transition_image_layout(exec, texture.image, vk::ImageLayout::eTransferDstOptimal,
                                    vk::ImageLayout::eShaderReadOnlyOptimal, 1);
        };

        return move_data_to_gpu_buffer_staging(upload_info, device);
    }
} // namespace agrb
