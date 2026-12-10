#include <agrb/descriptors.hpp>
#include <vulkan/vulkan_to_string.hpp>

namespace agrb
{
    // *************** Descriptor Set Layout *********************

    descriptor_set_layout::descriptor_set_layout(device &device, const acul::hashmap<u32, descriptor_binding> &bindings)
        : _device(device), _bindings{bindings}
    {
        acul::vector<vk::DescriptorSetLayoutBinding> set_layout_bindings{};
        acul::vector<vk::DescriptorBindingFlags> set_layout_binding_flags{};
        bool has_binding_flags = false;
        for (auto kv : bindings)
        {
            const auto &binding = kv.second;
            set_layout_bindings.push_back(binding.layout);
            set_layout_binding_flags.push_back(binding.flags);
            has_binding_flags = has_binding_flags || binding.flags != vk::DescriptorBindingFlags{};
        }
        vk::DescriptorSetLayoutCreateInfo layout_info;
        layout_info.setBindingCount(set_layout_bindings.size()).setPBindings(set_layout_bindings.data());
        vk::DescriptorSetLayoutBindingFlagsCreateInfo flags_info{};
        if (has_binding_flags)
        {
            flags_info.setBindingCount(set_layout_binding_flags.size()).setPBindingFlags(set_layout_binding_flags.data());
            layout_info.setPNext(&flags_info);
        }
        if (_device.vk_device.createDescriptorSetLayout(&layout_info, nullptr, &_descriptor_set_layout,
                                                        _device.loader) != vk::Result::eSuccess)
            throw acul::runtime_error("Failed to create descriptor set layout");
    }

    // *************** Descriptor Pool *********************

    bool descriptor_pool::allocate_descriptor(const vk::DescriptorSetLayout descriptor_set_layout,
                                              vk::DescriptorSet &descriptor) const
    {
        vk::DescriptorSetAllocateInfo alloc_info;
        alloc_info.setDescriptorPool(_descriptor_pool).setDescriptorSetCount(1).setPSetLayouts(&descriptor_set_layout);

        // Might want to create a "descriptor pool manager" class that handles this case, and builds
        // a new pool whenever an old pool fills up. But this is beyond our current scope
        return _device.vk_device.allocateDescriptorSets(&alloc_info, &descriptor, _device.loader) ==
               vk::Result::eSuccess;
    }

    // *************** Descriptor Writer *********************

    descriptor_writer &descriptor_writer::write_buffer(u32 binding, vk::DescriptorBufferInfo *buffer_info)
    {
        ACUL_ASSERT(_set_layout._bindings.count(binding) == 1 && "Layout does not contain specified binding");
        const auto &binding_description = _set_layout._bindings[binding].layout;
        ACUL_ASSERT(binding_description.descriptorCount == 1 &&
               "Binding single descriptor info, but binding expects multiple");

        vk::WriteDescriptorSet write;
        write.descriptorType = binding_description.descriptorType;
        write.dstBinding = binding;
        write.pBufferInfo = buffer_info;
        write.descriptorCount = 1;

        _writes.push_back(write);
        return *this;
    }

    descriptor_writer &descriptor_writer::write_image(u32 binding, vk::DescriptorImageInfo *image_info)
    {
        ACUL_ASSERT(_set_layout._bindings.count(binding) == 1 && "Layout does not contain specified binding");
        const auto &binding_description = _set_layout._bindings[binding].layout;
        ACUL_ASSERT(binding_description.descriptorCount == 1 &&
               "Binding single descriptor info, but binding expects multiple");

        vk::WriteDescriptorSet write;
        write.descriptorType = binding_description.descriptorType;
        write.dstBinding = binding;
        write.pImageInfo = image_info;
        write.descriptorCount = 1;

        _writes.push_back(write);
        return *this;
    }
} // namespace agrb
