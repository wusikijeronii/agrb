#include <acul/optional.hpp>
#include <acul/algorithm.hpp>
#include <agrb/device.hpp>

#define DEVICE_QUEUE_GRAPHICS 0
#define DEVICE_QUEUE_PRESENT  1
#define DEVICE_QUEUE_COMPUTE  2
#define DEVICE_QUEUE_COUNT    3

namespace agrb
{
    struct device_initializer
    {
        vk::Device &device;
        vk::Instance &instance;
        vk::PhysicalDevice &physical_device;
        vk::SurfaceKHR &surface;
#ifndef NDEBUG
        vk::DebugUtilsMessengerEXT &debug_messenger;
#endif
        VmaAllocator &allocator;
        device_create_ctx *create_ctx;
        device_runtime_data &runtime_data;
        vk::DispatchLoaderDynamic &loader;

        device_initializer(struct device &device, device_create_ctx *create_ctx)
            : device(device.vk_device),
              instance(device.instance),
              physical_device(device.physical_device),
              surface(device.surface),
#ifndef NDEBUG
              debug_messenger(device.debug_messenger),
#endif
              allocator(device.allocator),
              create_ctx(create_ctx),
              runtime_data(*create_ctx->runtime_data),
              loader(detail::g_devlib->dispatch_loader)
        {
        }

        void init(const acul::string &app_name, u32 version);
        void create_instance(const acul::string &app_name, u32 version);
        void pick_physical_device();
        bool is_device_suitable(vk::PhysicalDevice device, const acul::hashset<acul::string> &extensions,
                                acul::optional<u32> *family_indices);
        bool validate_physical_device(vk::PhysicalDevice device, acul::hashset<acul::string> &ext,
                                      acul::optional<u32> *indices);
        void create_logical_device();
        void create_allocator();
        acul::vector<bool> query_optional_features(vk::PhysicalDevice device);
#ifndef NDEBUG
        void setup_debug_messenger();
#endif
        void find_queue_families(acul::optional<u32> *dst, vk::PhysicalDevice device);
        void allocate_cmd_buf_pool(const vk::CommandPoolCreateInfo &createInfo, command_pool &dst, size_t primary,
                                   size_t secondary);
        void allocate_command_pools();
    };

    void assign_instance_extensions_default(device_create_ctx *ctx, const acul::set<acul::string> &ext,
                                            acul::vector<const char *> &dst)
    {
#ifndef NDEBUG
        dst.push_back(vk::EXTDebugUtilsExtensionName);
#endif
        if (ctx->present_ctx) ctx->present_ctx->assign_instance_extensions(ext, dst);
        for (const char *extension : ctx->instance_extensions_optional)
        {
            if (ext.find(extension) == ext.end()) continue;
            if (acul::find(dst.begin(), dst.end(), extension) != dst.end()) continue;
            dst.push_back(extension);
            if (ctx->runtime_data) ctx->runtime_data->mark_opt_instance_extension_supported(extension);
        }
    };

    void init_device(const acul::string &app_name, u32 version, device &device, device_create_ctx *create_ctx)
    {
        if (!create_ctx) throw acul::runtime_error("Failed to get create context");
        ACUL_ASSERT(create_ctx->runtime_data);
        device.rd = create_ctx->runtime_data;
        device_initializer init{device, create_ctx};
        init.init(app_name, version);
    }

    void destroy_device(device &device)
    {
        if (device.allocator)
        {
            vmaDestroyAllocator(device.allocator);
            device.allocator = nullptr;
        }
        if (device.vk_device)
        {
            device.vk_device.destroy(nullptr, device.loader);
            device.vk_device = nullptr;
        }
#ifndef NDEBUG
        if (device.instance && device.debug_messenger)
        {
            device.instance.destroyDebugUtilsMessengerEXT(device.debug_messenger, nullptr, device.loader);
            device.debug_messenger = nullptr;
        }
#endif
        if (device.instance)
        {
            device.instance.destroy(nullptr, device.loader);
            device.instance = nullptr;
        }
        device.physical_device = nullptr;
        device.surface = nullptr;
        device.rd = nullptr;
    }

    acul::vector<const char *> using_extensitions;

    void device_initializer::init(const acul::string &app_name, u32 version)
    {
        create_instance(app_name, version);
#ifndef NDEBUG
        if (create_ctx->debug_configurator) setup_debug_messenger();
#endif

        if (create_ctx->present_ctx)
        {
            if (create_ctx->present_ctx->create_surface(instance, surface, loader) != vk::Result::eSuccess)
                throw acul::runtime_error("Failed to create window surface");
        }
        pick_physical_device();
        create_logical_device();
        create_allocator();
        allocate_command_pools();
        auto &fence_pool = runtime_data.fence_pool;
        fence_pool.allocator.device = &device;
        fence_pool.allocator.loader = &loader;
        fence_pool.allocate(create_ctx->fence_pool_size);
    }

    bool check_validation_layers_support(const acul::vector<const char *> &validation_layers,
                                         vk::DispatchLoaderDynamic &loader)
    {
        auto available_layers = vk::enumerateInstanceLayerProperties(loader);
        return acul::all_of(validation_layers.begin(), validation_layers.end(), [&](const char *layer_name) {
            return acul::any_of(available_layers.begin(), available_layers.end(),
                               [&](const VkLayerProperties &layerProperties) {
                                   return strncmp(layer_name, layerProperties.layerName, 255) == 0;
                               });
        });
    }

    bool check_device_extension_support(const acul::hashset<acul::string> &all_extensions,
                                        device_create_ctx *create_ctx)
    {
        for (const auto &extension : create_ctx->device_extensions)
        {
            auto it = all_extensions.find(extension);
            if (it == all_extensions.end()) return false;
        }
        return true;
    }

    int get_device_rating(const acul::vector<const char *> &opt_extensions, vk::PhysicalDeviceProperties &properties)
    {
        int rating(0);
        // Properties
        // Type
        if (properties.deviceType == vk::PhysicalDeviceType::eDiscreteGpu)
            rating += 10;
        else if (properties.deviceType == vk::PhysicalDeviceType::eIntegratedGpu)
            rating += 5;

        // MSAA
        if (properties.limits.framebufferColorSampleCounts & vk::SampleCountFlagBits::e64)
            rating += 8;
        else if (properties.limits.framebufferColorSampleCounts & vk::SampleCountFlagBits::e32)
            rating += 7;
        else if (properties.limits.framebufferColorSampleCounts & vk::SampleCountFlagBits::e16)
            rating += 6;
        else if (properties.limits.framebufferColorSampleCounts & vk::SampleCountFlagBits::e8)
            rating += 5;
        else if (properties.limits.framebufferColorSampleCounts & vk::SampleCountFlagBits::e4)
            rating += 4;
        else if (properties.limits.framebufferColorSampleCounts & vk::SampleCountFlagBits::e2)
            rating += 2;

        // Textures
        if (properties.limits.maxImageDimension2D > 65536)
            rating += 8;
        else if (properties.limits.maxImageDimension2D > 32768)
            rating += 6;
        else if (properties.limits.maxImageDimension2D > 16384)
            rating += 4;
        else if (properties.limits.maxImageDimension2D > 8192)
            rating += 2;
        else if (properties.limits.maxImageDimension2D > 4096)
            rating += 1;

        // Work threads
        if (properties.limits.maxComputeWorkGroupCount[0] > 65536)
            rating += 8;
        else if (properties.limits.maxComputeWorkGroupCount[0] > 32768)
            rating += 6;
        else if (properties.limits.maxComputeWorkGroupCount[0] > 16384)
            rating += 4;
        else if (properties.limits.maxComputeWorkGroupCount[0] > 8192)
            rating += 2;
        else if (properties.limits.maxComputeWorkGroupCount[0] > 4096)
            rating += 1;

        // Extension support
        rating += opt_extensions.size();
        return rating;
    }

    acul::vector<const char *> get_supported_opt_ext(
        const acul::hashset<acul::string> &all_extensions,
        const acul::vector<device_create_ctx::optional_device_extension> &opt_extensions,
        const acul::vector<bool> &optional_features)
    {
        acul::vector<const char *> supported_extensions;
        for (const auto &extension : opt_extensions)
        {
            if (all_extensions.find(extension.extension) == all_extensions.end()) continue;
            if (extension.feature_id != AGRB_FEATURE_ID_UNKNOWN &&
                (extension.feature_id >= optional_features.size() || !optional_features[extension.feature_id]))
                continue;
            supported_extensions.push_back(extension.extension);
        }
        return supported_extensions;
    }

    acul::vector<bool> device_initializer::query_optional_features(vk::PhysicalDevice physical)
    {
        if (!create_ctx->device_features_optional_next) return {};
        vk::PhysicalDeviceFeatures2 features;
        features.setPNext(create_ctx->device_features_optional_next);
        physical.getFeatures2(&features, loader);

        acul::vector<bool> supported;
        for (auto *feature = reinterpret_cast<VkBaseOutStructure *>(create_ctx->device_features_optional_next); feature;
             feature = feature->pNext)
        {
            const auto *value = reinterpret_cast<const VkBool32 *>(feature + 1);
            supported.push_back(*value == VK_TRUE);
        }
        return supported;
    }

    vk::SampleCountFlagBits get_max_msaa(const vk::PhysicalDeviceProperties2 &properties)
    {
        if (properties.properties.limits.sampledImageColorSampleCounts & vk::SampleCountFlagBits::e64)
            return vk::SampleCountFlagBits::e64;
        if (properties.properties.limits.sampledImageColorSampleCounts & vk::SampleCountFlagBits::e32)
            return vk::SampleCountFlagBits::e32;
        if (properties.properties.limits.sampledImageColorSampleCounts & vk::SampleCountFlagBits::e16)
            return vk::SampleCountFlagBits::e16;
        if (properties.properties.limits.sampledImageColorSampleCounts & vk::SampleCountFlagBits::e8)
            return vk::SampleCountFlagBits::e8;
        if (properties.properties.limits.sampledImageColorSampleCounts & vk::SampleCountFlagBits::e4)
            return vk::SampleCountFlagBits::e4;
        if (properties.properties.limits.sampledImageColorSampleCounts & vk::SampleCountFlagBits::e2)
            return vk::SampleCountFlagBits::e2;
        return vk::SampleCountFlagBits::e1;
    }

    void device_initializer::pick_physical_device()
    {
        acul::vector<const char *> extensions_optional;
        acul::hashset<acul::string> extensions;
        auto &queues = runtime_data.queues;
        auto devices = instance.enumeratePhysicalDevices(loader);
        acul::optional<u32> indices[DEVICE_QUEUE_COUNT];
        if (create_ctx->ph_selector)
        {
            auto *device = create_ctx->ph_selector->request(devices);
            if (device)
            {
                if (validate_physical_device(*device, extensions, indices))
                {
                    physical_device = *device;
                    runtime_data.properties2.pNext = create_ctx->device_physical_next;
                    runtime_data.properties2.properties = physical_device.getProperties(loader);
                }
                else
                    create_ctx->ph_selector->response(false, device, loader);
            }
        }

        if (!physical_device)
        {
            int max_rating = 0;
            for (const auto &device : devices)
            {
                if (validate_physical_device(device, extensions, indices))
                {
                    runtime_data.properties2.pNext = create_ctx->device_physical_next;
                    runtime_data.properties2 = device.getProperties2(loader);
                    const auto features_tmp = query_optional_features(device);
                    auto opt_tmp =
                        get_supported_opt_ext(extensions, create_ctx->device_extensions_optional, features_tmp);
                    int rating = get_device_rating(opt_tmp, runtime_data.properties2.properties);
                    if (rating > max_rating)
                    {
                        max_rating = rating;
                        extensions_optional = opt_tmp;
                        physical_device = device;
                    }
                }
            }

            if (!physical_device) throw acul::runtime_error("Failed to find a suitable GPU");
        }

        validate_physical_device(physical_device, extensions, indices);
        const auto optional_feature_support = query_optional_features(physical_device);
        extensions_optional =
            get_supported_opt_ext(extensions, create_ctx->device_extensions_optional, optional_feature_support);

        if (create_ctx->ph_selector) create_ctx->ph_selector->response(true, &physical_device, loader);
        queues.graphics.family_id = indices[DEVICE_QUEUE_GRAPHICS];
        queues.present.family_id = indices[DEVICE_QUEUE_PRESENT];
        queues.compute.family_id = indices[DEVICE_QUEUE_COMPUTE];
        for (auto *extension : extensions_optional) runtime_data._extensions.emplace(extension);

        runtime_data.memory_properties = physical_device.getMemoryProperties(loader);

        using_extensitions.clear();
        using_extensitions.insert(using_extensitions.end(), create_ctx->device_extensions.begin(),
                                  create_ctx->device_extensions.end());
        using_extensitions.insert(using_extensitions.end(), extensions_optional.begin(), extensions_optional.end());
        ACUL_ASSERT(queues.graphics.family_id.has_value() && queues.compute.family_id.has_value());
    }

    inline bool is_family_indices_complete(acul::optional<u32> *dst, bool check_present)
    {
        bool ret = dst[DEVICE_QUEUE_GRAPHICS].has_value() && dst[DEVICE_QUEUE_COMPUTE].has_value();
        return check_present ? ret && dst[DEVICE_QUEUE_PRESENT].has_value() : ret;
    }

    void device_initializer::find_queue_families(acul::optional<u32> *dst, vk::PhysicalDevice device)
    {
        auto queueFamilies = device.getQueueFamilyProperties(loader);

        int i = 0;
        for (const auto &queueFamily : queueFamilies)
        {
            if (queueFamily.queueFlags & vk::QueueFlagBits::eGraphics) dst[DEVICE_QUEUE_GRAPHICS] = i;
            if (queueFamily.queueFlags & vk::QueueFlagBits::eCompute) dst[DEVICE_QUEUE_COMPUTE] = i;
            if (create_ctx->present_ctx)
                if (device.getSurfaceSupportKHR(i, surface, loader)) dst[DEVICE_QUEUE_PRESENT] = i;
            if (is_family_indices_complete(dst, create_ctx->present_ctx != nullptr)) break;
            i++;
        }
    }

    bool device_initializer::is_device_suitable(vk::PhysicalDevice device,
                                                const acul::hashset<acul::string> &extensions,
                                                acul::optional<u32> *family_indices)
    {
        bool ret = check_device_extension_support(extensions, create_ctx) &&
                   is_family_indices_complete(family_indices, create_ctx->present_ctx != nullptr);
        if (!create_ctx->present_ctx) return ret;
        bool swapchain_adequate = false;
        swapchain_support_details swapchain_support = query_swapchain_support(device, surface, loader);
        swapchain_adequate = !swapchain_support.formats.empty() && !swapchain_support.present_modes.empty();
        return ret && family_indices[DEVICE_QUEUE_PRESENT].has_value() && swapchain_adequate;
    }

    bool device_initializer::validate_physical_device(vk::PhysicalDevice device, acul::hashset<acul::string> &ext,
                                                      acul::optional<u32> *indices)
    {
        auto available_extensions = device.enumerateDeviceExtensionProperties(nullptr, loader);
        ext.clear();
        for (const auto &extension : available_extensions) ext.insert(extension.extensionName.data());
        find_queue_families(indices, device);
        return is_device_suitable(device, ext, indices);
    }

    vk::SampleCountFlagBits get_max_usable_sample_count(vk::PhysicalDeviceProperties properties)
    {
        auto counts = properties.limits.framebufferColorSampleCounts & properties.limits.framebufferDepthSampleCounts;
        if (counts & vk::SampleCountFlagBits::e64) return vk::SampleCountFlagBits::e64;
        if (counts & vk::SampleCountFlagBits::e32) return vk::SampleCountFlagBits::e32;
        if (counts & vk::SampleCountFlagBits::e16) return vk::SampleCountFlagBits::e16;
        if (counts & vk::SampleCountFlagBits::e8) return vk::SampleCountFlagBits::e8;
        if (counts & vk::SampleCountFlagBits::e4) return vk::SampleCountFlagBits::e4;
        if (counts & vk::SampleCountFlagBits::e2) return vk::SampleCountFlagBits::e2;
        return vk::SampleCountFlagBits::e1;
    }

    void device_initializer::create_logical_device()
    {
        acul::vector<vk::DeviceQueueCreateInfo> queue_create_infos;
        auto &queues = runtime_data.queues;
        ACUL_ASSERT(queues.graphics.family_id.has_value() && queues.compute.family_id.has_value());
        acul::set<u32> unique_queue_families = {queues.graphics.family_id.value(), queues.compute.family_id.value()};
        if (create_ctx->present_ctx) unique_queue_families.insert(queues.present.family_id.value());
        f32 queue_priority = 1.0f;
        for (u32 queue_family : unique_queue_families)
            queue_create_infos.emplace_back(vk::DeviceQueueCreateFlags(), queue_family, 1, &queue_priority);

        acul::vector<VkBaseOutStructure *> optional_feature_nodes;
        for (auto *feature = reinterpret_cast<VkBaseOutStructure *>(create_ctx->device_features_optional_next); feature;
             feature = feature->pNext)
            optional_feature_nodes.push_back(feature);

        acul::vector<bool> enabled_feature_nodes(optional_feature_nodes.size(), false);
        for (const auto &extension : create_ctx->device_extensions_optional)
        {
            if (extension.feature_id == AGRB_FEATURE_ID_UNKNOWN ||
                extension.feature_id >= enabled_feature_nodes.size() ||
                !runtime_data.is_opt_extension_supported(extension.extension))
                continue;
            enabled_feature_nodes[extension.feature_id] = true;
        }

        void *device_logical_next = create_ctx->device_logical_next;
        for (size_t i = optional_feature_nodes.size(); i > 0u; --i)
        {
            if (!enabled_feature_nodes[i - 1u]) continue;
            optional_feature_nodes[i - 1u]->pNext = reinterpret_cast<VkBaseOutStructure *>(device_logical_next);
            device_logical_next = optional_feature_nodes[i - 1u];
        }

        vk::DeviceCreateInfo create_info;
        create_info.setQueueCreateInfoCount(static_cast<u32>(queue_create_infos.size()))
            .setPQueueCreateInfos(queue_create_infos.data())
            .setEnabledExtensionCount(static_cast<u32>(using_extensitions.size()))
            .setPpEnabledExtensionNames(using_extensitions.data())
            .setPEnabledFeatures(&create_ctx->device_features)
            .setPNext(device_logical_next);
        device = physical_device.createDevice(create_info, nullptr, loader);

        queues.graphics.vk_queue = device.getQueue(queues.graphics.family_id.value(), 0, loader);
        queues.compute.vk_queue = device.getQueue(queues.compute.family_id.value(), 0, loader);
        if (create_ctx->present_ctx)
            queues.present.vk_queue = device.getQueue(queues.present.family_id.value(), 0, loader);
    }

    void device_initializer::create_allocator()
    {
        VmaVulkanFunctions vma_functions = {};
        vma_functions.vkGetInstanceProcAddr =
            reinterpret_cast<PFN_vkGetInstanceProcAddr>(instance.getProcAddr("vkGetInstanceProcAddr", loader));
        vma_functions.vkGetDeviceProcAddr =
            reinterpret_cast<PFN_vkGetDeviceProcAddr>(device.getProcAddr("vkGetDeviceProcAddr", loader));

        VmaAllocatorCreateInfo allocatorInfo = {};
        allocatorInfo.physicalDevice = physical_device;
        allocatorInfo.device = device;
        allocatorInfo.instance = instance;
        allocatorInfo.pVulkanFunctions = &vma_functions;
        allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_2;
        allocatorInfo.flags = VMA_ALLOCATOR_CREATE_KHR_DEDICATED_ALLOCATION_BIT;
        if (vmaCreateAllocator(&allocatorInfo, &allocator) != VK_SUCCESS)
            throw acul::runtime_error("Failed to create memory allocator");
    }

#ifndef NDEBUG
    void device_initializer::setup_debug_messenger()
    {
        vk::DebugUtilsMessengerCreateInfoEXT create_info{};
        create_ctx->debug_configurator(create_info);
        debug_messenger = instance.createDebugUtilsMessengerEXT(create_info, nullptr, loader);
    }
#endif

    void device_initializer::create_instance(const acul::string &app_name, u32 version)
    {
        auto &vklib = detail::g_devlib->vklib;
        if (!vklib.success()) throw acul::runtime_error("Failed to load Vulkan library");
        auto get_instance_proc_addr = vklib.getProcAddress<PFN_vkGetInstanceProcAddr>("vkGetInstanceProcAddr");
        loader.init(get_instance_proc_addr);
#ifndef NDEBUG
        if (!check_validation_layers_support(create_ctx->validation_layers, loader))
            throw acul::runtime_error("Validation layers requested, but not available!");
#endif
        vk::ApplicationInfo app_info;
        app_info.setPApplicationName(app_name.c_str())
            .setApplicationVersion(version)
            .setPEngineName("No engine")
            .setEngineVersion(1)
            .setApiVersion(vk::ApiVersion12);

        vk::InstanceCreateInfo create_info({}, &app_info);

        acul::vector<const char *> extensions;
        acul::set<acul::string> available{};
        for (const auto &extension : vk::enumerateInstanceExtensionProperties(nullptr, loader))
            available.insert(extension.extensionName.data());
        extensions.clear();
        runtime_data.clear_opt_instance_extensions();
        create_ctx->assign_instance_extensions(create_ctx, available, extensions);
        create_info.setEnabledExtensionCount(static_cast<u32>(extensions.size()))
            .setPpEnabledExtensionNames(extensions.data());

#ifndef NDEBUG
        if (create_ctx->debug_configurator)
        {
            vk::DebugUtilsMessengerCreateInfoEXT debug_create_info{};
            create_ctx->debug_configurator(debug_create_info);
            create_info.setEnabledLayerCount(static_cast<u32>(create_ctx->validation_layers.size()))
                .setPpEnabledLayerNames(create_ctx->validation_layers.data())
                .pNext = (VkDebugUtilsMessengerCreateInfoEXT *)&debug_create_info;
        }
#endif
        loader.init(get_instance_proc_addr);
        instance = vk::createInstance(create_info, nullptr, loader);
        if (!instance) throw acul::runtime_error("Failed to create vk:instance");
        loader.init(instance);
    }

    void device_initializer::allocate_cmd_buf_pool(const vk::CommandPoolCreateInfo &create_info, command_pool &dst,
                                                   size_t primary, size_t secondary)
    {
        dst.vk_pool = device.createCommandPool(create_info, nullptr, loader);
        dst.primary.allocator.device = &device;
        dst.primary.allocator.loader = &loader;
        dst.primary.allocator.command_pool = &dst.vk_pool;
        dst.primary.allocate(primary);

        dst.secondary.allocator.device = &device;
        dst.secondary.allocator.loader = &loader;
        dst.secondary.allocator.command_pool = &runtime_data.queues.graphics.pool.vk_pool;
        dst.secondary.allocate(secondary);
    }

    void device_initializer::allocate_command_pools()
    {
        auto &queues = runtime_data.queues;
        vk::CommandPoolCreateInfo graphics_pool_info;
        graphics_pool_info
            .setFlags(vk::CommandPoolCreateFlagBits::eTransient | vk::CommandPoolCreateFlagBits::eResetCommandBuffer)
            .setQueueFamilyIndex(queues.graphics.family_id.value());
        allocate_cmd_buf_pool(graphics_pool_info, queues.graphics.pool, 5, 10);

        vk::CommandPoolCreateInfo compute_pool_info;
        compute_pool_info
            .setFlags(vk::CommandPoolCreateFlagBits::eTransient | vk::CommandPoolCreateFlagBits::eResetCommandBuffer)
            .setQueueFamilyIndex(queues.compute.family_id.value());
        allocate_cmd_buf_pool(compute_pool_info, queues.compute.pool, 2, 2);
    }
} // namespace agrb
