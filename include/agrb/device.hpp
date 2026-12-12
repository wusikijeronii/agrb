#pragma once
#include <acul/optional.hpp>
#include <acul/utility.hpp>
#include <acul/hash/hashset.hpp>
#include <acul/set.hpp>
#if defined(__clang__)
    #pragma clang diagnostic push
    #pragma clang diagnostic ignored "-Wnullability-completeness"
#endif
#include <vk_mem_alloc.h>
#if defined(__clang__)
    #pragma clang diagnostic pop
#endif
#include <acul/string/string.hpp>
#include <acul/vector.hpp>
#include "agrb.hpp"
#include "pool.hpp"

#define AGRB_FEATURE_ID_UNKNOWN UINT32_MAX

namespace agrb
{
    /// @brief Swapchain details
    struct swapchain_support_details
    {
        vk::SurfaceCapabilitiesKHR capabilities;
        std::vector<vk::SurfaceFormatKHR> formats;
        std::vector<vk::PresentModeKHR> present_modes;
    };

    struct device
    {
        vk::Instance instance;
        vk::Device vk_device;
        vk::PhysicalDevice physical_device;
        VmaAllocator allocator = nullptr;
        vk::SurfaceKHR surface;
        vk::DispatchLoaderDynamic &loader;
        struct device_runtime_data *rd;

        device() : loader(detail::g_devlib->dispatch_loader), rd(nullptr) {}

        void destroy_window_surface(vk::DispatchLoaderDynamic &dispatch_loader)
        {
            if (!instance || !surface) return;
            instance.destroySurfaceKHR(surface, nullptr, dispatch_loader);
            surface = nullptr;
        }

        /// @brief Check whether the specified format supports linear filtration
        /// @param format VK format to check
        bool supports_linear_filter(vk::Format format, vk::DispatchLoaderDynamic &dispatch_loader)
        {
            vk::FormatProperties props = physical_device.getFormatProperties(format, dispatch_loader);
            if (props.optimalTilingFeatures & vk::FormatFeatureFlagBits::eSampledImageFilterLinear) return true;
            return false;
        }

        /// @brief Find supported color format by current physical device
        /// @param candidates Candidates to search
        /// @param tiling Image tiling type
        /// @param features VK format features
        /// @return Filtered format on success
        vk::Format find_supported_format(const acul::vector<vk::Format> &candidates, vk::ImageTiling tiling,
                                         vk::FormatFeatureFlags features)
        {
            for (vk::Format format : candidates)
            {
                vk::FormatProperties props = physical_device.getFormatProperties(format, loader);
                if (tiling == vk::ImageTiling::eLinear && (props.linearTilingFeatures & features) == features)
                    return format;
                else if (tiling == vk::ImageTiling::eOptimal && (props.optimalTilingFeatures & features) == features)
                    return format;
            }
            throw acul::runtime_error("Failed to find supported format");
        }

        inline swapchain_support_details query_swapchain_support();
#ifndef NDEBUG
        vk::DebugUtilsMessengerEXT debug_messenger;
#endif
    };

    class device_present_ctx
    {
    public:
        virtual ~device_present_ctx() = default;

        virtual vk::Result create_surface(vk::Instance &instance, vk::SurfaceKHR &surface,
                                          vk::DispatchLoaderDynamic &loader) = 0;

        virtual void assign_instance_extensions(const acul::set<acul::string> &ext,
                                                acul::vector<const char *> &dst) = 0;
    };

    template <vk::CommandBufferLevel Level>
    struct command_buffer_allocation
    {
        vk::Device *device;
        vk::CommandPool *command_pool;
        vk::DispatchLoaderDynamic *loader;

        void alloc(vk::CommandBuffer *pBuffers, size_t size)
        {
            vk::CommandBufferAllocateInfo allocInfo(*command_pool, Level, size);
            auto res = device->allocateCommandBuffers(&allocInfo, pBuffers, *loader);
            if (res != vk::Result::eSuccess) throw acul::bad_alloc(size);
        }

        void release(vk::CommandBuffer &buffer)
        {
            // No need 'cos all buffers will be destroying after call VkDestroyCommandPool
        }
    };

    using primary_command_buffer_pool =
        resource_pool<vk::CommandBuffer, command_buffer_allocation<vk::CommandBufferLevel::ePrimary>>;
    using secondary_command_buffer_pool =
        resource_pool<vk::CommandBuffer, command_buffer_allocation<vk::CommandBufferLevel::eSecondary>>;

    struct command_pool
    {
        vk::CommandPool vk_pool;
        primary_command_buffer_pool primary;
        secondary_command_buffer_pool secondary;
    };

    struct queue_family_info
    {
        acul::optional<u32> family_id;
        vk::Queue vk_queue;
        command_pool pool;
    };

    struct device_queue_group
    {
        queue_family_info graphics;
        queue_family_info compute;
        queue_family_info present;

        void destroy(vk::Device device, vk::DispatchLoaderDynamic &loader)
        {
            if (!device) return;
            const auto graphics_pool = graphics.pool.vk_pool;
            if (graphics_pool)
            {
                device.destroyCommandPool(graphics_pool, nullptr, loader);
                graphics.pool.vk_pool = nullptr;
                graphics.pool.primary.clear();
                graphics.pool.secondary.clear();
            }
            if (compute.pool.vk_pool && compute.pool.vk_pool != graphics_pool)
            {
                device.destroyCommandPool(compute.pool.vk_pool, nullptr, loader);
                compute.pool.vk_pool = nullptr;
                compute.pool.primary.clear();
                compute.pool.secondary.clear();
            }
        }
    };

    struct fence_pool_alloc
    {
        vk::Device *device = nullptr;
        vk::DispatchLoaderDynamic *loader = nullptr;

        void alloc(vk::Fence *pFences, size_t size)
        {
            vk::FenceCreateFlags flags = vk::FenceCreateFlagBits::eSignaled;
            vk::FenceCreateInfo create_info(flags);
            for (size_t i = 0; i < size; ++i) pFences[i] = device->createFence(create_info, nullptr, *loader);
        }

        void release(vk::Fence &fence)
        {
            if (!device || !*device || !fence) return;
            device->destroyFence(fence, nullptr, *loader);
            fence = nullptr;
        }
    };

    struct device_runtime_data
    {
        device_queue_group queues;
        vk::PhysicalDeviceProperties2 properties2;
        vk::PhysicalDeviceMemoryProperties memory_properties;
        resource_pool<vk::Fence, fence_pool_alloc> fence_pool;

        void destroy(vk::Device &device, vk::DispatchLoaderDynamic &loader)
        {
            if (!device) return;
            queues.destroy(device, loader);
            if (fence_pool.allocator.device)
            {
                fence_pool.destroy();
                fence_pool.allocator.device = nullptr;
                fence_pool.allocator.loader = nullptr;
            }
        }

        /// @brief Get aligned size for UBO buffer by current physical device
        /// @param original_size Size of original buffer
        size_t get_aligned_ubo_size(size_t original_size) const
        {
            size_t min_ubo_alignment = properties2.properties.limits.minUniformBufferOffsetAlignment;
            if (min_ubo_alignment > 0)
                original_size = (original_size + min_ubo_alignment - 1) & ~(min_ubo_alignment - 1);
            return original_size;
        }

        vk::PhysicalDeviceProperties &get_device_properties() { return properties2.properties; }

        bool is_opt_extension_supported(const char *extension) const { return contains_extension(_extensions, extension); }
        bool is_opt_instance_extension_supported(const char *extension)
        { return contains_extension(_instance_extensions, extension); }
        void mark_opt_instance_extension_supported(const char *extension) { _instance_extensions.emplace(extension); }
        void clear_opt_instance_extensions() { _instance_extensions.clear(); }

    private:
        acul::hashset<acul::string> _extensions;
        acul::hashset<acul::string> _instance_extensions;

        static bool contains_extension(const acul::hashset<acul::string> &extensions, const char *extension)
        {
            if (!extension) return false;
            return extensions.find(extension) != extensions.end();
        }

        friend struct device_initializer;
    };

    /**
     * @class physical_device_selector
     * @brief Abstract base class for selecting a physical device in Vulkan.
     *
     * This class defines the interface for selecting a physical device in Vulkan
     *
     * This class is designed to be subclassed and implemented by specific device selectors, which can then provide
     * their own implementation of these methods.
     */
    class physical_device_selector
    {
    public:
        virtual ~physical_device_selector() = default;

        /**
         * @brief Request a physical device from a list of available physical devices.
         *
         * @param devices The list of available physical devices.
         * @return A pointer to the selected physical device.
         */
        virtual const vk::PhysicalDevice *request(const std::vector<vk::PhysicalDevice> &devices) = 0;

        /**
         * @brief Indicate the success or failure of the device selection process.
         *
         * @param success A boolean indicating the success status.
         */
        virtual void response(bool success, const vk::PhysicalDevice *device, vk::DispatchLoaderDynamic &loader) = 0;
    };

    class device_create_ctx
    {
    public:
        struct optional_device_extension
        {
            const char *extension;
            // Ordinal of the feature structure in device_features_optional_next.
            u32 feature_id = AGRB_FEATURE_ID_UNKNOWN;
        };

        acul::vector<const char *> validation_layers;
        acul::vector<const char *> instance_extensions_optional;
        acul::vector<const char *> device_extensions;
        acul::vector<optional_device_extension> device_extensions_optional;
        // Each node represents one optional feature; its first VkBool32 is the queried support value.
        void *device_features_optional_next = nullptr;
        size_t fence_pool_size;
        vk::PhysicalDeviceFeatures device_features;
        void *device_logical_next = nullptr;
        void *device_physical_next = nullptr;
        device_runtime_data *runtime_data = nullptr;
        physical_device_selector *ph_selector = nullptr;
#ifndef NDEBUG
        void (*debug_configurator)(vk::DebugUtilsMessengerCreateInfoEXT &) = nullptr;
#endif

        // Callback types
        using PFN_assign_instance_extensions = void (*)(device_create_ctx *, const acul::set<acul::string> &,
                                                        acul::vector<const char *> &);
        PFN_assign_instance_extensions assign_instance_extensions;

        device_present_ctx *present_ctx;

        inline device_create_ctx();

        device_create_ctx &set_validation_layers(const acul::vector<const char *> &validation_layers)
        {
            this->validation_layers = validation_layers;
            return *this;
        }

        device_create_ctx &set_instance_extensions_optional(const acul::vector<const char *> &extensions)
        {
            instance_extensions_optional = extensions;
            return *this;
        }

        device_create_ctx &set_device_extensions(const acul::vector<const char *> &extensions)
        {
            device_extensions = extensions;
            return *this;
        }

        device_create_ctx &set_device_extensions_optional(const acul::vector<optional_device_extension> &extensions)
        {
            device_extensions_optional = extensions;
            return *this;
        }

        device_create_ctx &set_device_extensions_optional(acul::initializer_list<const char *> extensions)
        {
            device_extensions_optional.clear();
            device_extensions_optional.reserve(extensions.size());
            for (const char *extension : extensions) device_extensions_optional.push_back({extension});
            return *this;
        }

        device_create_ctx &set_device_extensions_optional(const acul::vector<const char *> &extensions)
        {
            device_extensions_optional.clear();
            device_extensions_optional.reserve(extensions.size());
            for (const char *extension : extensions) device_extensions_optional.push_back({extension});
            return *this;
        }

        device_create_ctx &set_device_features_optional(void *pNext)
        {
            device_features_optional_next = pNext;
            return *this;
        }

        device_create_ctx &set_fence_pool_size(size_t fence_pool_size)
        {
            this->fence_pool_size = fence_pool_size;
            return *this;
        }

        device_create_ctx &set_present_ctx(device_present_ctx *ctx)
        {
            present_ctx = ctx;
            return *this;
        }

        device_create_ctx &set_assign_instance_extensions(PFN_assign_instance_extensions callback)
        {
            assign_instance_extensions = callback;
            return *this;
        }

        device_create_ctx &set_ph_selector(physical_device_selector *selector)
        {
            ph_selector = selector;
            return *this;
        }

        device_create_ctx &set_device_logical_next(void *pNext)
        {
            device_logical_next = pNext;
            return *this;
        }

        device_create_ctx &set_device_physical_next(void *pNext)
        {
            device_physical_next = pNext;
            return *this;
        }

        device_create_ctx &set_runtime_data(device_runtime_data *data)
        {
            this->runtime_data = data;
            return *this;
        }

#ifndef NDEBUG
        device_create_ctx &set_debug_configurator(void (*configurator)(vk::DebugUtilsMessengerCreateInfoEXT &))
        {
            debug_configurator = configurator;
            return *this;
        }
#endif
    };

    AGRB_EXPORT void assign_instance_extensions_default(device_create_ctx *ctx, const acul::set<acul::string> &ext,
                                                        acul::vector<const char *> &dst);

    inline device_create_ctx::device_create_ctx()
        : device_features_optional_next(nullptr),
          fence_pool_size(0),
          device_logical_next(nullptr),
          device_physical_next(nullptr),
          runtime_data(nullptr),
          ph_selector(nullptr),
          assign_instance_extensions(assign_instance_extensions_default),
          present_ctx(nullptr)
    {
    }

    inline swapchain_support_details query_swapchain_support(vk::PhysicalDevice device, vk::SurfaceKHR surface,
                                                             vk::DispatchLoaderDynamic &loader)
    {
        swapchain_support_details details;
        details.capabilities = device.getSurfaceCapabilitiesKHR(surface, loader);
        details.formats = device.getSurfaceFormatsKHR(surface, loader);
        details.present_modes = device.getSurfacePresentModesKHR(surface, loader);
        return details;
    }

    inline swapchain_support_details device::query_swapchain_support()
    { return agrb::query_swapchain_support(physical_device, surface, loader); }

    AGRB_EXPORT void init_device(const acul::string &app_name, u32 version, device &device,
                                 device_create_ctx *create_ctx);

    AGRB_EXPORT void destroy_device(device &device);

    /// @brief Get maximum MSAA sample count for a physical device
    /// @param properties Physical device properties
    /// @return Maximum MSAA sample count
    AGRB_EXPORT vk::SampleCountFlagBits get_max_msaa(const vk::PhysicalDeviceProperties2 &properties);
} // namespace agrb
