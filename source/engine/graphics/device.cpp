#include "context.h"
#include "log.h"

#include "../engine.h"

namespace engine
{
    static AutoCVarBool cVarRHIHDRFeatureEnable(
        "r.RHI.HDREnable",
        "Enable hdr feature or not.",
        "RHI",
        true,
        CVarFlags::ReadOnly
    );

    static AutoCVarBool cVarRHIRayTraceFeatureEnable(
        "r.RHI.RayTraceEnable",
        "Enable ray trace feature or not.",
        "RHI",
        true,
        CVarFlags::ReadOnly
    );

    static AutoCVarBool cVarRHIDLSSFeatureEnable(
        "r.RHI.DLSS",
        "Enable dlss feature or not.",
        "RHI",
        true,
        CVarFlags::ReadOnly
    );

    // Disable one requested feature when the physical device doesn't expose it (needed for MoltenVK, which
    // supports a subset of the features the engine asks for).
    #define RHI_KEEP_FEATURE(req, sup, field)                                                              \
        if ((req).field && !(sup).field)                                                                   \
        {                                                                                                  \
            (req).field = VK_FALSE;                                                                        \
            LOG_RHI_WARN("Device feature '{}' is not supported by this gpu, it will be disabled.", #field); \
        }

    // Abort with a readable message when an essential feature is missing.
    #define RHI_REQUIRE_FEATURE(sup, field)                                                                \
        if (!(sup).field)                                                                                  \
        {                                                                                                  \
            LOG_RHI_FATAL("Essential device feature '{}' is not supported by this gpu/driver.", #field);   \
        }

    void VulkanContext::initDeviceAndQueue()
    {
        ASSERT(m_gpu != VK_NULL_HANDLE, "You must select one gpu before init device.");

        // Query all useful device extensions.
        uint32_t deviceExtensionCount;
        vkEnumerateDeviceExtensionProperties(m_gpu, nullptr, &deviceExtensionCount, nullptr);
        std::vector<VkExtensionProperties> availableDeviceExtensions(deviceExtensionCount);
        vkEnumerateDeviceExtensionProperties(m_gpu, nullptr, &deviceExtensionCount, availableDeviceExtensions.data());

        // Helper function for find extension exist or not.
        auto existDeviceExtension = [&](const char* name)
        {
            for (auto& availableExtension : availableDeviceExtensions)
            {
                if (strcmp(availableExtension.extensionName, name) == 0)
                {
                    return true;
                }
            }
            return false;
        };

        // >>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>
        // Vulkan extension open.

        std::vector<const char*> deviceExtensionNames{ };

        auto tryInsertIfExistExtension = [&](const char* name)
        {
            if (existDeviceExtension(name))
            {
                deviceExtensionNames.push_back(name);
                return true;
            }
            return false;
        };

        // Vulkan portability (MoltenVK on macOS). The spec requires enabling this extension on any device that advertises it.
        // NOTE: use the string literal so we don't need VK_ENABLE_BETA_EXTENSIONS headers.
        m_graphicsSupportStates.bPortability = tryInsertIfExistExtension("VK_KHR_portability_subset");
        if (m_graphicsSupportStates.bPortability)
        {
            LOG_RHI_INFO("Vulkan portability device (MoltenVK) detected, enabling portability compatibility paths.");
        }

        // Basic device extensions. Most of them are promoted to core in Vulkan 1.1/1.2/1.3, so only enable
        // what the driver really lists, a missing promoted extension is not an error.
        tryInsertIfExistExtension(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
        tryInsertIfExistExtension(VK_KHR_MAINTENANCE1_EXTENSION_NAME);
        tryInsertIfExistExtension(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME);
        tryInsertIfExistExtension(VK_KHR_MAINTENANCE3_EXTENSION_NAME);
        tryInsertIfExistExtension(VK_KHR_16BIT_STORAGE_EXTENSION_NAME);
        tryInsertIfExistExtension(VK_KHR_8BIT_STORAGE_EXTENSION_NAME);

        // Push descriptor is used everywhere by the render passes, no fallback exists.
        if (!tryInsertIfExistExtension(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME))
        {
            LOG_RHI_FATAL("Require device extension {} which is not supported by this gpu/driver.", VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);
        }

        // Only used for wireframe state which is currently compiled out, so completely optional.
        const bool bExtendedDynamicState3Ext = tryInsertIfExistExtension(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME);

        // Add swapchain extension for windows application.
        if (m_engine->isWindowApplication())
        {
            deviceExtensionNames.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        }

        // HDR extension.
        m_graphicsSupportStates.bSupportHDR = m_engine->isWindowApplication() && cVarRHIHDRFeatureEnable.get();
        if (m_graphicsSupportStates.bSupportHDR)
        {
            m_graphicsSupportStates.bSupportHDR &= tryInsertIfExistExtension(VK_EXT_HDR_METADATA_EXTENSION_NAME);
        }

        // Raytracing extension.
        // NOTE: Metal has no Vulkan ray tracing exposure in MoltenVK, so this is always off on portability devices.
        m_graphicsSupportStates.bSupportRaytrace = cVarRHIRayTraceFeatureEnable.get() && (!m_graphicsSupportStates.bPortability);
        if (m_graphicsSupportStates.bSupportRaytrace)
        {
            m_graphicsSupportStates.bSupportRaytrace &= tryInsertIfExistExtension(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
            m_graphicsSupportStates.bSupportRaytrace &= tryInsertIfExistExtension(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
            m_graphicsSupportStates.bSupportRaytrace &= tryInsertIfExistExtension(VK_KHR_RAY_QUERY_EXTENSION_NAME);
            m_graphicsSupportStates.bSupportRaytrace &= tryInsertIfExistExtension(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
        }

        //
        // <<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<


        // >>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>
        // Vulkan feature enabled.

        // Standard core features.
        VkPhysicalDeviceFeatures         enable10GpuFeatures = {}; // vulkan 1.0
        VkPhysicalDeviceVulkan11Features enable11GpuFeatures = {}; // vulkan 1.1
        VkPhysicalDeviceVulkan12Features enable12GpuFeatures = {}; // vulkan 1.2
        VkPhysicalDeviceVulkan13Features enable13GpuFeatures = {}; // vulkan 1.3

        // Raytracing features.
        VkPhysicalDeviceAccelerationStructureFeaturesKHR accelFeature{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR };
        VkPhysicalDeviceRayTracingPipelineFeaturesKHR rtPipelineFeature{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR };
        VkPhysicalDeviceRayQueryFeaturesKHR rayQueryFeatures{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };

        VkPhysicalDeviceExtendedDynamicState3FeaturesEXT dynamicStateFeatures { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT };

        // Enable gpu features 1.0 here.
        enable10GpuFeatures.samplerAnisotropy = true;
        enable10GpuFeatures.depthClamp = true;
        enable10GpuFeatures.shaderSampledImageArrayDynamicIndexing = true;
        enable10GpuFeatures.multiDrawIndirect = VK_TRUE;
        enable10GpuFeatures.drawIndirectFirstInstance = VK_TRUE;
        enable10GpuFeatures.independentBlend = VK_TRUE;
        enable10GpuFeatures.multiViewport = VK_TRUE;
        enable10GpuFeatures.fragmentStoresAndAtomics = VK_TRUE;
        enable10GpuFeatures.shaderInt16 = VK_TRUE;
        enable10GpuFeatures.fillModeNonSolid = VK_TRUE;
        enable10GpuFeatures.depthBiasClamp = VK_TRUE;
        enable10GpuFeatures.vertexPipelineStoresAndAtomics = VK_TRUE;

        // Enable gpu features 1.1 here.
        enable11GpuFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
        enable11GpuFeatures.pNext = &enable12GpuFeatures;
        enable11GpuFeatures.shaderDrawParameters = VK_TRUE;

        // Enable gpu features 1.2 here.
        enable12GpuFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        enable12GpuFeatures.pNext = &enable13GpuFeatures;
        enable12GpuFeatures.drawIndirectCount = VK_TRUE;
        enable12GpuFeatures.imagelessFramebuffer = VK_TRUE;
        enable12GpuFeatures.separateDepthStencilLayouts = VK_TRUE;
        enable12GpuFeatures.descriptorIndexing = VK_TRUE;
        enable12GpuFeatures.runtimeDescriptorArray = VK_TRUE;
        enable12GpuFeatures.descriptorBindingPartiallyBound = VK_TRUE;
        enable12GpuFeatures.descriptorBindingVariableDescriptorCount = VK_TRUE;
        enable12GpuFeatures.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
        enable12GpuFeatures.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
        enable12GpuFeatures.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
        enable12GpuFeatures.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
        enable12GpuFeatures.shaderStorageBufferArrayNonUniformIndexing = VK_TRUE;
        enable12GpuFeatures.timelineSemaphore = VK_TRUE;
        enable12GpuFeatures.bufferDeviceAddress = VK_TRUE;
        enable12GpuFeatures.shaderFloat16 = VK_TRUE;
        enable12GpuFeatures.hostQueryReset = VK_TRUE;

        // Enable gpu features 1.3 here.
        enable13GpuFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        enable13GpuFeatures.dynamicRendering = VK_TRUE;
        enable13GpuFeatures.synchronization2 = VK_TRUE;
        enable13GpuFeatures.maintenance4 = VK_TRUE;

        // Query what the gpu really supports and drop everything else (MoltenVK implements a subset).
        {
            VkPhysicalDeviceFeatures2 supportFeatures2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
            VkPhysicalDeviceVulkan11Features support11{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES };
            VkPhysicalDeviceVulkan12Features support12{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
            VkPhysicalDeviceVulkan13Features support13{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
            VkPhysicalDeviceExtendedDynamicState3FeaturesEXT supportEds3{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT };

            supportFeatures2.pNext = &support11;
            support11.pNext = &support12;
            support12.pNext = &support13;
            if (bExtendedDynamicState3Ext)
            {
                support13.pNext = &supportEds3;
            }
            vkGetPhysicalDeviceFeatures2(m_gpu, &supportFeatures2);

            const auto& s10 = supportFeatures2.features;

            // Essential features: there is no fallback in the renderer.
            RHI_REQUIRE_FEATURE(support13, dynamicRendering);
            RHI_REQUIRE_FEATURE(support13, synchronization2);
            RHI_REQUIRE_FEATURE(support12, descriptorIndexing);
            RHI_REQUIRE_FEATURE(support12, runtimeDescriptorArray);
            RHI_REQUIRE_FEATURE(support12, descriptorBindingPartiallyBound);

            // Everything else is optional.
            RHI_KEEP_FEATURE(enable10GpuFeatures, s10, samplerAnisotropy);
            RHI_KEEP_FEATURE(enable10GpuFeatures, s10, depthClamp);
            RHI_KEEP_FEATURE(enable10GpuFeatures, s10, shaderSampledImageArrayDynamicIndexing);
            RHI_KEEP_FEATURE(enable10GpuFeatures, s10, multiDrawIndirect);
            RHI_KEEP_FEATURE(enable10GpuFeatures, s10, drawIndirectFirstInstance);
            RHI_KEEP_FEATURE(enable10GpuFeatures, s10, independentBlend);
            RHI_KEEP_FEATURE(enable10GpuFeatures, s10, multiViewport);
            RHI_KEEP_FEATURE(enable10GpuFeatures, s10, fragmentStoresAndAtomics);
            RHI_KEEP_FEATURE(enable10GpuFeatures, s10, shaderInt16);
            RHI_KEEP_FEATURE(enable10GpuFeatures, s10, fillModeNonSolid);
            RHI_KEEP_FEATURE(enable10GpuFeatures, s10, depthBiasClamp);
            RHI_KEEP_FEATURE(enable10GpuFeatures, s10, vertexPipelineStoresAndAtomics);

            RHI_KEEP_FEATURE(enable11GpuFeatures, support11, shaderDrawParameters);

            RHI_KEEP_FEATURE(enable12GpuFeatures, support12, drawIndirectCount);
            RHI_KEEP_FEATURE(enable12GpuFeatures, support12, imagelessFramebuffer);
            RHI_KEEP_FEATURE(enable12GpuFeatures, support12, separateDepthStencilLayouts);
            RHI_KEEP_FEATURE(enable12GpuFeatures, support12, descriptorBindingVariableDescriptorCount);
            RHI_KEEP_FEATURE(enable12GpuFeatures, support12, shaderSampledImageArrayNonUniformIndexing);
            RHI_KEEP_FEATURE(enable12GpuFeatures, support12, descriptorBindingUpdateUnusedWhilePending);
            RHI_KEEP_FEATURE(enable12GpuFeatures, support12, descriptorBindingSampledImageUpdateAfterBind);
            RHI_KEEP_FEATURE(enable12GpuFeatures, support12, descriptorBindingStorageBufferUpdateAfterBind);
            RHI_KEEP_FEATURE(enable12GpuFeatures, support12, shaderStorageBufferArrayNonUniformIndexing);
            RHI_KEEP_FEATURE(enable12GpuFeatures, support12, timelineSemaphore);
            RHI_KEEP_FEATURE(enable12GpuFeatures, support12, bufferDeviceAddress);
            RHI_KEEP_FEATURE(enable12GpuFeatures, support12, shaderFloat16);
            RHI_KEEP_FEATURE(enable12GpuFeatures, support12, hostQueryReset);

            RHI_KEEP_FEATURE(enable13GpuFeatures, support13, maintenance4);

            // Indirect draw count: the renderer has a compat path (see RHICmdDrawIndirectCountCompat).
            m_graphicsSupportStates.bSupportDrawIndirectCount = enable12GpuFeatures.drawIndirectCount;
            if (!m_graphicsSupportStates.bSupportDrawIndirectCount)
            {
                LOG_RHI_WARN("vkCmdDrawIndirectCount is not available, falling back to fixed-count vkCmdDrawIndirect.");
            }

            if (bExtendedDynamicState3Ext)
            {
                dynamicStateFeatures.extendedDynamicState3PolygonMode = supportEds3.extendedDynamicState3PolygonMode;
            }
        }

        auto* optionalNext = &enable13GpuFeatures.pNext;


        // Raytrace.
        if (m_graphicsSupportStates.bSupportRaytrace)
        {
            (*optionalNext) = &accelFeature;

            accelFeature.pNext = &rtPipelineFeature;
            rtPipelineFeature.pNext = &rayQueryFeatures;

            accelFeature.accelerationStructure   = VK_TRUE;
            rtPipelineFeature.rayTracingPipeline = VK_TRUE;
            rayQueryFeatures.rayQuery            = VK_TRUE;

            optionalNext = &rayQueryFeatures.pNext;
        }

        // Dynamic state.
        if (bExtendedDynamicState3Ext)
        {
            (*optionalNext) = &dynamicStateFeatures;
            optionalNext = &dynamicStateFeatures.pNext;
        }

        // Other features in the future.
        (*optionalNext) = nullptr;

        //
        // <<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<

        // Prepare graphics queue.
        uint32_t queueFamilyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(m_gpu, &queueFamilyCount, nullptr);
        std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(m_gpu, &queueFamilyCount, queueFamilies.data());

        // NOTE: queueFamilies sort by VkQueueFlagBits in my nVidia graphics card, no ensure the order is same with AMD graphics card.
        //       The engine prefers dedicated compute / transfer families for async work. Drivers like MoltenVK only expose a
        //       single "universal" family with very few queues, then compute/copy work falls back to the graphics family.
        int32_t graphicsFamilyIndex = -1;
        int32_t dedicatedComputeFamilyIndex = -1;
        int32_t dedicatedCopyFamilyIndex = -1;

        for (uint32_t queueIndex = 0; queueIndex < queueFamilyCount; queueIndex++)
        {
            const auto& queueFamily = queueFamilies[queueIndex];

            const bool bSupportGraphics = queueFamily.queueFlags & VK_QUEUE_GRAPHICS_BIT;
            const bool bSupportCompute = (!bSupportGraphics) && (queueFamily.queueFlags & VK_QUEUE_COMPUTE_BIT); // Only support compute queue.
            const bool bSupportCopy = (!bSupportGraphics) && (!bSupportCompute) && (queueFamily.queueFlags & VK_QUEUE_TRANSFER_BIT); // Only support copy queue.

            if (bSupportGraphics && graphicsFamilyIndex < 0)
            {
                graphicsFamilyIndex = (int32_t)queueIndex;
            }
            else if (bSupportCompute && dedicatedComputeFamilyIndex < 0)
            {
                dedicatedComputeFamilyIndex = (int32_t)queueIndex;
            }
            else if (bSupportCopy && dedicatedCopyFamilyIndex < 0)
            {
                dedicatedCopyFamilyIndex = (int32_t)queueIndex;
            }
        }

        ASSERT(graphicsFamilyIndex >= 0, "No graphics queue family found on this gpu.");

        m_queues.graphicsFamily = (uint32_t)graphicsFamilyIndex;
        m_queues.computeFamily  = (dedicatedComputeFamilyIndex >= 0) ? (uint32_t)dedicatedComputeFamilyIndex : m_queues.graphicsFamily;
        m_queues.copyFamily     = (dedicatedCopyFamilyIndex    >= 0) ? (uint32_t)dedicatedCopyFamilyIndex    : m_queues.graphicsFamily;

        const uint32_t graphicsQueueCounts = queueFamilies[graphicsFamilyIndex].queueCount;
        const uint32_t computeQueueCounts = (dedicatedComputeFamilyIndex >= 0) ? queueFamilies[dedicatedComputeFamilyIndex].queueCount : 0u;
        const uint32_t copyQueueCounts    = (dedicatedCopyFamilyIndex    >= 0) ? queueFamilies[dedicatedCopyFamilyIndex].queueCount    : 0u;

        std::vector<VkDeviceQueueCreateInfo> queueCreateInfos;

        // Prepare queue priority. all 0.5f.
        std::vector<float> graphicsQueuePriority(graphicsQueueCounts, 0.5f);
        std::vector<float>   computeQueuePriority(computeQueueCounts, 0.5f);
        std::vector<float>         copyQueuePriority(copyQueueCounts, 0.5f);

        // Major queue use for present and render UI.
        graphicsQueuePriority[0] = 1.0f;

        // Major compute queue and second major graphics queue.
        if (computeQueueCounts > 0) computeQueuePriority[0] = 0.8f;
        if (graphicsQueueCounts > 1) graphicsQueuePriority[1] = 0.8f;

        VkDeviceQueueCreateInfo queueCreateInfo{};
        queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queueCreateInfo.queueFamilyIndex = m_queues.graphicsFamily;
        queueCreateInfo.queueCount = graphicsQueueCounts;
        queueCreateInfo.pQueuePriorities = graphicsQueuePriority.data();
        queueCreateInfos.push_back(queueCreateInfo);

        if (computeQueueCounts > 0)
        {
            queueCreateInfo.queueFamilyIndex = m_queues.computeFamily;
            queueCreateInfo.queueCount = computeQueueCounts;
            queueCreateInfo.pQueuePriorities = computeQueuePriority.data();
            queueCreateInfos.push_back(queueCreateInfo);
        }

        if (copyQueueCounts > 0)
        {
            queueCreateInfo.queueFamilyIndex = m_queues.copyFamily;
            queueCreateInfo.queueCount = copyQueueCounts;
            queueCreateInfo.pQueuePriorities = copyQueuePriority.data();
            queueCreateInfos.push_back(queueCreateInfo);
        }

        VkDeviceCreateInfo createInfo{};
        VkPhysicalDeviceFeatures2 physicalDeviceFeatures2{};

        createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        createInfo.pQueueCreateInfos = queueCreateInfos.data();
        createInfo.queueCreateInfoCount = static_cast<uint32_t>(queueCreateInfos.size());

        // We use physical device features2.
        createInfo.pEnabledFeatures = nullptr;
        createInfo.pNext = &physicalDeviceFeatures2;
        {
            physicalDeviceFeatures2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            physicalDeviceFeatures2.features = enable10GpuFeatures;
            physicalDeviceFeatures2.pNext    = &enable11GpuFeatures;
        }

        // device extension.
        createInfo.enabledExtensionCount = static_cast<uint32_t>(deviceExtensionNames.size());
        createInfo.ppEnabledExtensionNames = deviceExtensionNames.data();

        // No special device layer, all control by instance layer.
        createInfo.ppEnabledLayerNames = NULL;
        createInfo.enabledLayerCount = 0;

        RHICheck(vkCreateDevice(m_gpu, &createInfo, nullptr, &m_device));

        // get major queues.
        std::vector<VkQueue> realGraphicsQueues(graphicsQueueCounts);
        for (uint32_t id = 0; id < graphicsQueueCounts; id++)
        {
            vkGetDeviceQueue(m_device, m_queues.graphicsFamily, id, &realGraphicsQueues[id]);
        }

        std::vector<VkQueue> realComputeQueues(computeQueueCounts);
        for (uint32_t id = 0; id < computeQueueCounts; id++)
        {
            vkGetDeviceQueue(m_device, m_queues.computeFamily, id, &realComputeQueues[id]);
        }

        std::vector<VkQueue> realCopyQueues(copyQueueCounts);
        for (uint32_t id = 0; id < copyQueueCounts; id++)
        {
            vkGetDeviceQueue(m_device, m_queues.copyFamily, id, &realCopyQueues[id]);
        }

        // The engine wants: >= 3 graphics queues (#0 major, #1 second major, #2.. normal), >= 2 compute queues, >= 1 copy queue.
        // Drivers with fewer queues (MoltenVK) get aliased queues. The aliased VkQueue is externally synchronized by lockQueues().
        constexpr uint32_t kMinGraphicsQueues = 3;
        constexpr uint32_t kMinComputeQueues  = 2;
        constexpr uint32_t kMinCopyQueues     = 1;

        auto buildQueues = [&](std::vector<VkQueue>& out, const std::vector<VkQueue>& real, uint32_t minCount, const std::vector<VkQueue>& fallbackPool, uint32_t fallbackOffset)
        {
            if (real.size() >= minCount)
            {
                out = real;
                return;
            }

            m_graphicsSupportStates.bQueuesAliased = true;
            out = real;
            const auto& pool = real.empty() ? fallbackPool : real;
            const uint32_t offset = real.empty() ? fallbackOffset : 0u;
            for (uint32_t i = (uint32_t)real.size(); i < minCount; i++)
            {
                out.push_back(pool[(offset + i) % pool.size()]);
            }
        };

        buildQueues(m_queues.graphcisQueues, realGraphicsQueues, kMinGraphicsQueues, realGraphicsQueues, 0);
        buildQueues(m_queues.computeQueues,  realComputeQueues,  kMinComputeQueues,  realGraphicsQueues, 1);
        buildQueues(m_queues.copyQueues,     realCopyQueues,     kMinCopyQueues,     realGraphicsQueues, 2);

        if (m_graphicsSupportStates.bQueuesAliased)
        {
            LOG_RHI_WARN("This gpu exposes only {} graphics queue(s), async queues are aliased and submissions will be serialized.", graphicsQueueCounts);
        }

        // After create, check feature state to ensure the device is actually support or not.
        if (m_graphicsSupportStates.bSupportRaytrace)
        {
            // Get the acceleration structure features, which we'll need later.
            VkPhysicalDeviceAccelerationStructureFeaturesKHR asFeatures{};
            asFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;

            VkPhysicalDeviceRayTracingPipelineFeaturesKHR rtPipelineFeatures{};
            rtPipelineFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;
            asFeatures.pNext = &rtPipelineFeatures;

            VkPhysicalDeviceFeatures2 deviceFeatures{};
            deviceFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            deviceFeatures.pNext = &asFeatures;

            vkGetPhysicalDeviceFeatures2(m_gpu, &deviceFeatures);

            m_graphicsSupportStates.bSupportRaytrace = (asFeatures.accelerationStructure && rtPipelineFeatures.rayTracingPipeline);
            if (!m_graphicsSupportStates.bSupportRaytrace)
            {
                LOG_WARN("Try enable hardware ray tracing, but no support in your machine, close here.");
            }
            else
            {
                LOG_TRACE("Raytrace extension and feature enable and opening...");
            }
        }
    }

    void VulkanContext::destroyDevice()
    {
        if (m_device != VK_NULL_HANDLE)
        {
            vkDestroyDevice(m_device, nullptr);
        }
    }
}
