#include <mol/vk/vk_api.h>

#include <std/sys/types.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#if CX_VK_COMPILED_IN
    #if defined(_WIN32)
        #include <windows.h>
    #else
        #include <dlfcn.h>
    #endif
#endif

namespace cx::vk {
    namespace {
        // One static reason slot: every failure path writes it and the gate reads
        // it. No allocation, no exceptions, safe from a noexcept path.
        char reason[256] = "vulkan: not tried yet";

        void explainText(char const* text) noexcept {
            std::snprintf(reason, sizeof(reason), "%s", text);
        }

#if CX_VK_COMPILED_IN
        // Only the Vulkan path needs the result code: a build without the headers
        // has no VkResult, and this file must still compile there (the mingw cross
        // build is exactly that case).
        void explain(char const* what, VkResult result) noexcept {
            if (result == VK_SUCCESS) {
                std::snprintf(reason, sizeof(reason), "vulkan: %s failed", what);
            } else {
                std::snprintf(reason, sizeof(reason), "vulkan: %s failed (VkResult %d)", what, static_cast<int>(result));
            }
        }
#endif
    }

    char const* unavailableReason() noexcept {
        return reason;
    }

#if CX_VK_COMPILED_IN
    namespace {
#if defined(_WIN32)
        void* openLoader() noexcept {
            return reinterpret_cast<void*>(LoadLibraryA("vulkan-1.dll"));
        }

        void* symbol(void* handle, char const* name) noexcept {
            return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(handle), name));
        }
#else
        void* openLoader() noexcept {
            // The loader's soname first (it dispatches to every installed ICD);
            // the unversioned name is a development-only fallback.
            void* handle = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
            if (handle == nullptr) {
                handle = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
            }

            return handle;
        }

        void* symbol(void* handle, char const* name) noexcept {
            return dlsym(handle, name);
        }
#endif

        bool deviceReady = false;
        Device sharedDevice;

        // One entry point table shared by every device probe: extension
        // enumeration is instance-level, so it is resolved with the rest.
        bool hasExtension(VkPhysicalDevice physical, char const* name) noexcept {
            Api& table = api();
            if (table.EnumerateDeviceExtensionProperties == nullptr) {
                return false;
            }
            uint32_t count = 0;
            if (table.EnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr) != VK_SUCCESS || count == 0u) {
                return false;
            }
            // VK_INCOMPLETE is normal here: the secondary call fills at most
            // the window it is given, and a device with more extensions than
            // that is not an error — an extension outside the window is simply
            // "not found" and the caller falls back.
            VkExtensionProperties properties[256] = {};
            count = count > 256u ? 256u : count;
            const VkResult listed = table.EnumerateDeviceExtensionProperties(physical, nullptr, &count, properties);
            if (listed != VK_SUCCESS && listed != VK_INCOMPLETE) {
                return false;
            }
            for (u32 i = 0; i < count; ++i) {
                if (std::strcmp(properties[i].extensionName, name) == 0) {
                    return true;
                }
            }

            return false;
        }

        // Creates the process-wide device. Every step names its own failure, so
        // `unavailableReason()` is a usable SKIP line for the gate.
        //
        // The device enables everything the modern path needs and nothing else,
        // even when the target will record the classic one: one process-wide
        // device can then record both paths, which is what the classic-vs-modern
        // identity test and `CX_VK_PATH=classic|dynamic` rely on.
        bool createDevice() noexcept {
            static bool tried = false;
            if (tried) {
                return sharedDevice.device != VK_NULL_HANDLE;
            }
            tried = true;

            void* loader = openLoader();
            if (loader == nullptr) {
                explainText("vulkan: no Vulkan loader (libvulkan.so.1 / vulkan-1.dll not found): SKIP");

                return false;
            }
            auto getInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(symbol(loader, "vkGetInstanceProcAddr"));
            if (getInstanceProcAddr == nullptr) {
                explainText("vulkan: the loader has no vkGetInstanceProcAddr: SKIP");

                return false;
            }
            auto enumerateInstanceVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(getInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
            uint32_t loaderVersion = VK_API_VERSION_1_0;
            if (enumerateInstanceVersion != nullptr && !succeed(enumerateInstanceVersion(&loaderVersion), "vkEnumerateInstanceVersion")) {
                return false;
            }
            if (VK_API_VERSION_MAJOR(loaderVersion) < 1 || (VK_API_VERSION_MAJOR(loaderVersion) == 1 && VK_API_VERSION_MINOR(loaderVersion) < 1)) {
                explainText("vulkan: the loader is older than 1.1: SKIP");

                return false;
            }
            // The instance asks for the newest version both ends know: the
            // modern path uses core 1.3 entry points, and an application may
            // only use API versions it requested here. This says nothing about
            // the device — a 1.2 ICD behind WSL interop still reports 1.2 in
            // `VkPhysicalDeviceProperties::apiVersion`, and the caps pick the
            // classic path for it.
#if defined(VK_VERSION_1_4)
            constexpr u32 maxApiVersion = VK_API_VERSION_1_4;
#elif defined(VK_VERSION_1_3)
            constexpr u32 maxApiVersion = VK_API_VERSION_1_3;
#else
            constexpr u32 maxApiVersion = VK_API_VERSION_1_2;
#endif
            const u32 apiVersion = loaderVersion < maxApiVersion ? loaderVersion : maxApiVersion;

            VkApplicationInfo application{};

            application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
            application.pApplicationName = "cxmol";
            application.applicationVersion = 1;
            application.pEngineName = "mol";
            application.apiVersion = apiVersion;

            VkInstanceCreateInfo instanceInfo{};

            instanceInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
            instanceInfo.pApplicationInfo = &application;
            // No layers, no extensions: an offscreen target needs neither a
            // surface nor a debug messenger, which is what keeps the gate
            // headless.
            VkInstance instance = VK_NULL_HANDLE;
            const VkResult created = reinterpret_cast<PFN_vkCreateInstance>(getInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance"))(&instanceInfo, nullptr, &instance);
            if (created == VK_ERROR_INCOMPATIBLE_DRIVER) {
                explainText("vulkan: no usable ICD (VK_ERROR_INCOMPATIBLE_DRIVER): check VK_ICD_FILENAMES / mesa-vulkan-drivers: SKIP");

                return false;
            }
            if (!succeed(created, "vkCreateInstance")) {
                return false;
            }

            Api& table = api();
            if (!table.load(getInstanceProcAddr, instance)) {
                explainText("vulkan: the loader is missing entry points this renderer needs: SKIP");

                return false;
            }

            uint32_t physicalCount = 0;
            if (!succeed(table.EnumeratePhysicalDevices(instance, &physicalCount, nullptr), "vkEnumeratePhysicalDevices")) {
                return false;
            }
            if (physicalCount == 0) {
                explainText("vulkan: the loader found no usable ICD (install mesa-vulkan-drivers or set VK_ICD_FILENAMES): SKIP");

                return false;
            }
            VkPhysicalDevice physicals[8] = {};
            physicalCount = physicalCount > 8u ? 8u : physicalCount;
            if (!succeed(table.EnumeratePhysicalDevices(instance, &physicalCount, physicals), "vkEnumeratePhysicalDevices")) {
                return false;
            }

            for (u32 i = 0; i < physicalCount; ++i) {
                VkPhysicalDeviceProperties properties{};
                table.GetPhysicalDeviceProperties(physicals[i], &properties);
                if (VK_API_VERSION_MAJOR(properties.apiVersion) < 1) {
                    continue;
                }

                uint32_t familyCount = 0;
                table.GetPhysicalDeviceQueueFamilyProperties(physicals[i], &familyCount, nullptr);
                if (familyCount == 0) {
                    continue;
                }
                // One graphics-capable family is all an offscreen target needs; a
                // separate transfer family is not worth a second queue.
                VkQueueFamilyProperties families[16] = {};
                familyCount = familyCount > 16u ? 16u : familyCount;
                table.GetPhysicalDeviceQueueFamilyProperties(physicals[i], &familyCount, families);
                u32 chosen = VK_QUEUE_FAMILY_IGNORED;
                for (u32 family = 0; family < familyCount; ++family) {
                    if ((families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0u && families[family].queueCount > 0u) {
                        chosen = family;
                        break;
                    }
                }
                if (chosen == VK_QUEUE_FAMILY_IGNORED) {
                    continue;
                }

                // ---- what this device advertises ---------------------------
                //
                // Core 1.3 features are queried through the versioned struct;
                // a 1.2 device through the two KHR feature structs, and only
                // when the extensions are advertised (a struct whose extension
                // is unsupported is invalid usage). Either way, caps false
                // means the classic path, never a crash.
                route::Caps caps;
                caps.apiVersion = properties.apiVersion;
                bool pushExtension = false;
                bool pushCore = false;
    #ifdef VK_KHR_push_descriptor
                pushExtension = hasExtension(physicals[i], VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);
    #endif
                if (caps.apiVersion >= VK_API_VERSION_1_3) {
                    VkPhysicalDeviceVulkan13Features supported13{};
                    supported13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    #if defined(VK_VERSION_1_4)
                    VkPhysicalDeviceVulkan14Features supported14{};
                    supported14.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES;
                    if (caps.apiVersion >= VK_API_VERSION_1_4) {
                        supported13.pNext = &supported14;
                    }
    #endif
                    VkPhysicalDeviceFeatures2 query{};
                    query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                    query.pNext = &supported13;
                    table.GetPhysicalDeviceFeatures2(physicals[i], &query);
                    caps.coreDynamicRendering = supported13.dynamicRendering == VK_TRUE;
                    caps.coreSynchronization2 = supported13.synchronization2 == VK_TRUE;
    #if defined(VK_VERSION_1_4)
                    pushCore = caps.apiVersion >= VK_API_VERSION_1_4 && supported14.pushDescriptor == VK_TRUE;
    #endif
                } else {
    #ifdef VK_KHR_dynamic_rendering
                    const bool khrDynamic = hasExtension(physicals[i], VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
                    VkPhysicalDeviceDynamicRenderingFeaturesKHR dynamicFeatures{};
                    dynamicFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR;
    #endif
    #ifdef VK_KHR_synchronization2
                    const bool khrSync = hasExtension(physicals[i], VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
                    VkPhysicalDeviceSynchronization2FeaturesKHR syncFeatures{};
                    syncFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR;
    #endif
                    VkPhysicalDeviceFeatures2 query{};
                    query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    #ifdef VK_KHR_dynamic_rendering
                    if (khrDynamic) {
                        dynamicFeatures.pNext = query.pNext;
                        query.pNext = &dynamicFeatures;
                    }
    #endif
    #ifdef VK_KHR_synchronization2
                    if (khrSync) {
                        syncFeatures.pNext = query.pNext;
                        query.pNext = &syncFeatures;
                    }
    #endif
                    if (query.pNext != nullptr) {
                        table.GetPhysicalDeviceFeatures2(physicals[i], &query);
                    }
    #ifdef VK_KHR_dynamic_rendering
                    caps.khrDynamicRendering = khrDynamic && dynamicFeatures.dynamicRendering == VK_TRUE;
    #endif
    #ifdef VK_KHR_synchronization2
                    caps.khrSynchronization2 = khrSync && syncFeatures.synchronization2 == VK_TRUE;
    #endif
                }
                caps.pushDescriptors = pushExtension || pushCore;

                // ---- one device for every path ------------------------------
                const char* enabledExtensions[4] = {};
                u32 enabledCount = 0;
                void* featureChain = nullptr;
                VkPhysicalDeviceVulkan13Features enable13{};
                enable13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    #if defined(VK_VERSION_1_4)
                VkPhysicalDeviceVulkan14Features enable14{};
                enable14.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES;
    #endif
    #ifdef VK_KHR_dynamic_rendering
                VkPhysicalDeviceDynamicRenderingFeaturesKHR enableDynamic{};
                enableDynamic.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR;
    #endif
    #ifdef VK_KHR_synchronization2
                VkPhysicalDeviceSynchronization2FeaturesKHR enableSync{};
                enableSync.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR;
    #endif
                if (caps.apiVersion >= VK_API_VERSION_1_3) {
                    // A 1.3 device takes the versioned struct; its false
                    // fields are "not requested", not "unsupported".
                    enable13.dynamicRendering = caps.coreDynamicRendering ? VK_TRUE : VK_FALSE;
                    enable13.synchronization2 = caps.coreSynchronization2 ? VK_TRUE : VK_FALSE;
    #if defined(VK_VERSION_1_4)
                    if (caps.apiVersion >= VK_API_VERSION_1_4) {
                        enable14.pushDescriptor = (pushCore && !pushExtension) ? VK_TRUE : VK_FALSE;
                        enable13.pNext = &enable14;
                    }
    #endif
                    featureChain = &enable13;
                } else {
    #ifdef VK_KHR_dynamic_rendering
                    if (caps.khrDynamicRendering) {
                        enableDynamic.dynamicRendering = VK_TRUE;
                        enableDynamic.pNext = featureChain;
                        featureChain = &enableDynamic;
                        enabledExtensions[enabledCount++] = VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME;
                    }
    #endif
    #ifdef VK_KHR_synchronization2
                    if (caps.khrSynchronization2) {
                        enableSync.synchronization2 = VK_TRUE;
                        enableSync.pNext = featureChain;
                        featureChain = &enableSync;
                        enabledExtensions[enabledCount++] = VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME;
                    }
    #endif
                }
    #ifdef VK_KHR_push_descriptor
                if (pushExtension) {
                    enabledExtensions[enabledCount++] = VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME;
                }
    #endif

                const float priority = 1.0f;
                VkDeviceQueueCreateInfo queueInfo{};
                queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
                queueInfo.queueFamilyIndex = chosen;
                queueInfo.queueCount = 1;
                queueInfo.pQueuePriorities = &priority;

                VkDeviceCreateInfo deviceInfo{};

                deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
                deviceInfo.queueCreateInfoCount = 1;
                deviceInfo.pQueueCreateInfos = &queueInfo;
                deviceInfo.pNext = featureChain;
                deviceInfo.enabledExtensionCount = enabledCount;
                deviceInfo.ppEnabledExtensionNames = enabledCount > 0u ? enabledExtensions : nullptr;
                VkDevice logical = VK_NULL_HANDLE;
                if (!succeed(table.CreateDevice(physicals[i], &deviceInfo, nullptr, &logical), "vkCreateDevice")) {
                    continue;
                }

                sharedDevice.instance = instance;
                sharedDevice.physical = physicals[i];
                sharedDevice.device = logical;
                sharedDevice.queueFamily = chosen;
                sharedDevice.apiVersion = properties.apiVersion;
                sharedDevice.caps = caps;
                // A promoted name resolves on every 1.4 loader, but its
                // dispatch entry exists only when the extension or the core
                // feature is enabled: calling the other spelling jumps through
                // a null slot. Null the one this device may not use.
                if (!caps.pushDescriptors) {
                    table.CmdPushDescriptorSetKHR = nullptr;
                    table.CmdPushDescriptorSet = nullptr;
                } else if (pushCore && !pushExtension) {
                    table.CmdPushDescriptorSetKHR = nullptr;
                } else {
                    table.CmdPushDescriptorSet = nullptr;
                }
                table.GetPhysicalDeviceMemoryProperties(physicals[i], &sharedDevice.memory);
                std::snprintf(sharedDevice.name, sizeof(sharedDevice.name), "%s", properties.deviceName);

                table.GetDeviceQueue(logical, chosen, 0, &sharedDevice.queue);

                VkCommandPoolCreateInfo poolInfo{};

                poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
                poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
                poolInfo.queueFamilyIndex = chosen;
                if (!succeed(table.CreateCommandPool(logical, &poolInfo, nullptr, &sharedDevice.commandPool), "vkCreateCommandPool")) {
                    table.DestroyDevice(logical, nullptr);
                    sharedDevice.device = VK_NULL_HANDLE;
                    continue;
                }

                deviceReady = true;
                reason[0] = '\0';

                return true;
            }

            explainText("vulkan: no Vulkan device with a graphics queue (WSL: only a wsl.exe interop launch sees the dozen driver): SKIP");

            return false;
        }
    }

    bool Api::valid() const noexcept {
        return CreateDevice != nullptr && DestroyDevice != nullptr && CreateImage != nullptr && CreateRenderPass != nullptr && CmdBeginRenderPass != nullptr && CmdEndRenderPass != nullptr;
    }

    bool Api::load(PFN_vkGetInstanceProcAddr getInstanceProcAddr, VkInstance instance) noexcept {
        const auto resolve = [getInstanceProcAddr, instance](char const* name) noexcept {
            return getInstanceProcAddr(instance, name);
        };

        DestroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(resolve("vkDestroyInstance"));
        EnumeratePhysicalDevices = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(resolve("vkEnumeratePhysicalDevices"));
        GetPhysicalDeviceProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(resolve("vkGetPhysicalDeviceProperties"));
        GetPhysicalDeviceQueueFamilyProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(resolve("vkGetPhysicalDeviceQueueFamilyProperties"));
        GetPhysicalDeviceMemoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(resolve("vkGetPhysicalDeviceMemoryProperties"));
        EnumerateDeviceExtensionProperties = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(resolve("vkEnumerateDeviceExtensionProperties"));
        GetPhysicalDeviceFeatures2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(resolve("vkGetPhysicalDeviceFeatures2"));
        CreateDevice = reinterpret_cast<PFN_vkCreateDevice>(resolve("vkCreateDevice"));
        GetDeviceQueue = reinterpret_cast<PFN_vkGetDeviceQueue>(resolve("vkGetDeviceQueue"));
        DestroyDevice = reinterpret_cast<PFN_vkDestroyDevice>(resolve("vkDestroyDevice"));
        DeviceWaitIdle = reinterpret_cast<PFN_vkDeviceWaitIdle>(resolve("vkDeviceWaitIdle"));

        CreateImage = reinterpret_cast<PFN_vkCreateImage>(resolve("vkCreateImage"));
        DestroyImage = reinterpret_cast<PFN_vkDestroyImage>(resolve("vkDestroyImage"));
        CreateImageView = reinterpret_cast<PFN_vkCreateImageView>(resolve("vkCreateImageView"));
        DestroyImageView = reinterpret_cast<PFN_vkDestroyImageView>(resolve("vkDestroyImageView"));
        CreateBuffer = reinterpret_cast<PFN_vkCreateBuffer>(resolve("vkCreateBuffer"));
        DestroyBuffer = reinterpret_cast<PFN_vkDestroyBuffer>(resolve("vkDestroyBuffer"));
        AllocateMemory = reinterpret_cast<PFN_vkAllocateMemory>(resolve("vkAllocateMemory"));
        FreeMemory = reinterpret_cast<PFN_vkFreeMemory>(resolve("vkFreeMemory"));
        BindImageMemory = reinterpret_cast<PFN_vkBindImageMemory>(resolve("vkBindImageMemory"));
        BindBufferMemory = reinterpret_cast<PFN_vkBindBufferMemory>(resolve("vkBindBufferMemory"));
        GetImageMemoryRequirements = reinterpret_cast<PFN_vkGetImageMemoryRequirements>(resolve("vkGetImageMemoryRequirements"));
        GetBufferMemoryRequirements = reinterpret_cast<PFN_vkGetBufferMemoryRequirements>(resolve("vkGetBufferMemoryRequirements"));
        MapMemory = reinterpret_cast<PFN_vkMapMemory>(resolve("vkMapMemory"));
        UnmapMemory = reinterpret_cast<PFN_vkUnmapMemory>(resolve("vkUnmapMemory"));

        CreateShaderModule = reinterpret_cast<PFN_vkCreateShaderModule>(resolve("vkCreateShaderModule"));
        DestroyShaderModule = reinterpret_cast<PFN_vkDestroyShaderModule>(resolve("vkDestroyShaderModule"));
        CreatePipelineLayout = reinterpret_cast<PFN_vkCreatePipelineLayout>(resolve("vkCreatePipelineLayout"));
        DestroyPipelineLayout = reinterpret_cast<PFN_vkDestroyPipelineLayout>(resolve("vkDestroyPipelineLayout"));
        CreateGraphicsPipelines = reinterpret_cast<PFN_vkCreateGraphicsPipelines>(resolve("vkCreateGraphicsPipelines"));
        DestroyPipeline = reinterpret_cast<PFN_vkDestroyPipeline>(resolve("vkDestroyPipeline"));
        CreateSampler = reinterpret_cast<PFN_vkCreateSampler>(resolve("vkCreateSampler"));
        DestroySampler = reinterpret_cast<PFN_vkDestroySampler>(resolve("vkDestroySampler"));

        CreateDescriptorSetLayout = reinterpret_cast<PFN_vkCreateDescriptorSetLayout>(resolve("vkCreateDescriptorSetLayout"));
        DestroyDescriptorSetLayout = reinterpret_cast<PFN_vkDestroyDescriptorSetLayout>(resolve("vkDestroyDescriptorSetLayout"));
        CreateDescriptorPool = reinterpret_cast<PFN_vkCreateDescriptorPool>(resolve("vkCreateDescriptorPool"));
        DestroyDescriptorPool = reinterpret_cast<PFN_vkDestroyDescriptorPool>(resolve("vkDestroyDescriptorPool"));
        AllocateDescriptorSets = reinterpret_cast<PFN_vkAllocateDescriptorSets>(resolve("vkAllocateDescriptorSets"));
        UpdateDescriptorSets = reinterpret_cast<PFN_vkUpdateDescriptorSets>(resolve("vkUpdateDescriptorSets"));

        CreateCommandPool = reinterpret_cast<PFN_vkCreateCommandPool>(resolve("vkCreateCommandPool"));
        DestroyCommandPool = reinterpret_cast<PFN_vkDestroyCommandPool>(resolve("vkDestroyCommandPool"));
        AllocateCommandBuffers = reinterpret_cast<PFN_vkAllocateCommandBuffers>(resolve("vkAllocateCommandBuffers"));
        FreeCommandBuffers = reinterpret_cast<PFN_vkFreeCommandBuffers>(resolve("vkFreeCommandBuffers"));
        ResetCommandBuffer = reinterpret_cast<PFN_vkResetCommandBuffer>(resolve("vkResetCommandBuffer"));
        BeginCommandBuffer = reinterpret_cast<PFN_vkBeginCommandBuffer>(resolve("vkBeginCommandBuffer"));
        EndCommandBuffer = reinterpret_cast<PFN_vkEndCommandBuffer>(resolve("vkEndCommandBuffer"));

        CmdPipelineBarrier = reinterpret_cast<PFN_vkCmdPipelineBarrier>(resolve("vkCmdPipelineBarrier"));
        CmdCopyBufferToImage = reinterpret_cast<PFN_vkCmdCopyBufferToImage>(resolve("vkCmdCopyBufferToImage"));
        CmdCopyImageToBuffer = reinterpret_cast<PFN_vkCmdCopyImageToBuffer>(resolve("vkCmdCopyImageToBuffer"));
        CmdBindPipeline = reinterpret_cast<PFN_vkCmdBindPipeline>(resolve("vkCmdBindPipeline"));
        CmdBindDescriptorSets = reinterpret_cast<PFN_vkCmdBindDescriptorSets>(resolve("vkCmdBindDescriptorSets"));
        CmdBindVertexBuffers = reinterpret_cast<PFN_vkCmdBindVertexBuffers>(resolve("vkCmdBindVertexBuffers"));
        CmdBindIndexBuffer = reinterpret_cast<PFN_vkCmdBindIndexBuffer>(resolve("vkCmdBindIndexBuffer"));
        CmdSetViewport = reinterpret_cast<PFN_vkCmdSetViewport>(resolve("vkCmdSetViewport"));
        CmdSetScissor = reinterpret_cast<PFN_vkCmdSetScissor>(resolve("vkCmdSetScissor"));
        CmdDrawIndexed = reinterpret_cast<PFN_vkCmdDrawIndexed>(resolve("vkCmdDrawIndexed"));
        CmdPushConstants = reinterpret_cast<PFN_vkCmdPushConstants>(resolve("vkCmdPushConstants"));
        CreateRenderPass = reinterpret_cast<PFN_vkCreateRenderPass>(resolve("vkCreateRenderPass"));
        DestroyRenderPass = reinterpret_cast<PFN_vkDestroyRenderPass>(resolve("vkDestroyRenderPass"));
        CreateFramebuffer = reinterpret_cast<PFN_vkCreateFramebuffer>(resolve("vkCreateFramebuffer"));
        DestroyFramebuffer = reinterpret_cast<PFN_vkDestroyFramebuffer>(resolve("vkDestroyFramebuffer"));
        CmdBeginRenderPass = reinterpret_cast<PFN_vkCmdBeginRenderPass>(resolve("vkCmdBeginRenderPass"));
        CmdEndRenderPass = reinterpret_cast<PFN_vkCmdEndRenderPass>(resolve("vkCmdEndRenderPass"));
        CmdNextSubpass = reinterpret_cast<PFN_vkCmdNextSubpass>(resolve("vkCmdNextSubpass"));
        CmdDraw = reinterpret_cast<PFN_vkCmdDraw>(resolve("vkCmdDraw"));
        CmdClearColorImage = reinterpret_cast<PFN_vkCmdClearColorImage>(resolve("vkCmdClearColorImage"));
        CmdBeginRendering = reinterpret_cast<PFN_vkCmdBeginRendering>(resolve("vkCmdBeginRendering"));
        CmdEndRendering = reinterpret_cast<PFN_vkCmdEndRendering>(resolve("vkCmdEndRendering"));
        CmdPipelineBarrier2 = reinterpret_cast<PFN_vkCmdPipelineBarrier2>(resolve("vkCmdPipelineBarrier2"));
        QueueSubmit2 = reinterpret_cast<PFN_vkQueueSubmit2>(resolve("vkQueueSubmit2"));
    #ifdef VK_KHR_push_descriptor
        CmdPushDescriptorSetKHR = reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(resolve("vkCmdPushDescriptorSetKHR"));
    #endif
    #if defined(VK_VERSION_1_4)
        CmdPushDescriptorSet = reinterpret_cast<PFN_vkCmdPushDescriptorSet>(resolve("vkCmdPushDescriptorSet"));
    #endif

        CreateFence = reinterpret_cast<PFN_vkCreateFence>(resolve("vkCreateFence"));
        DestroyFence = reinterpret_cast<PFN_vkDestroyFence>(resolve("vkDestroyFence"));
        ResetFences = reinterpret_cast<PFN_vkResetFences>(resolve("vkResetFences"));
        WaitForFences = reinterpret_cast<PFN_vkWaitForFences>(resolve("vkWaitForFences"));
        QueueSubmit = reinterpret_cast<PFN_vkQueueSubmit>(resolve("vkQueueSubmit"));
        QueueWaitIdle = reinterpret_cast<PFN_vkQueueWaitIdle>(resolve("vkQueueWaitIdle"));

        return valid() && DestroyImageView != nullptr && CreateShaderModule != nullptr && QueueSubmit != nullptr;
    }

    bool Api::supports(route::Path path, bool pushDescriptors) const noexcept {
        return missingEntrypoint(path, pushDescriptors) == nullptr;
    }

    char const* Api::missingEntrypoint(route::Path path, bool pushDescriptors) const noexcept {
        // The same table the unit tests feed fake pointers to: one place decides
        // whether a path is recordable, so a missing entry point is a named
        // reason instead of a null call.
        route::Entrypoints table;
        table.createRenderPass = reinterpret_cast<void const*>(CreateRenderPass);
        table.createFramebuffer = reinterpret_cast<void const*>(CreateFramebuffer);
        table.beginRenderPass = reinterpret_cast<void const*>(CmdBeginRenderPass);
        table.endRenderPass = reinterpret_cast<void const*>(CmdEndRenderPass);
        table.beginRendering = reinterpret_cast<void const*>(CmdBeginRendering);
        table.endRendering = reinterpret_cast<void const*>(CmdEndRendering);
        table.pipelineBarrier2 = reinterpret_cast<void const*>(CmdPipelineBarrier2);
        table.queueSubmit2 = reinterpret_cast<void const*>(QueueSubmit2);
    #ifdef VK_KHR_push_descriptor
        table.pushDescriptorSet = reinterpret_cast<void const*>(CmdPushDescriptorSetKHR);
    #endif
    #if defined(VK_VERSION_1_4)
        if (table.pushDescriptorSet == nullptr) {
            table.pushDescriptorSet = reinterpret_cast<void const*>(CmdPushDescriptorSet);
        }
    #endif

        return route::missingEntrypoint(path, table, pushDescriptors);
    }

    void Api::pushDescriptorSet(VkCommandBuffer commands, VkPipelineLayout layout, u32 firstSet, u32 writeCount, VkWriteDescriptorSet const* writes) const noexcept {
    #ifdef VK_KHR_push_descriptor
        if (CmdPushDescriptorSetKHR != nullptr) {
            CmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, firstSet, writeCount, writes);

            return;
        }
    #endif
    #if defined(VK_VERSION_1_4)
        if (CmdPushDescriptorSet != nullptr) {
            CmdPushDescriptorSet(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, firstSet, writeCount, writes);
        }
    #endif
    }

    Api& api() noexcept {
        static Api table;

        return table;
    }

    Device* device() noexcept {
        return createDevice() ? &sharedDevice : nullptr;
    }

    bool available() noexcept {
        return device() != nullptr;
    }

    route::Caps deviceCaps() noexcept {
        Device* shared = device();

        return shared != nullptr ? shared->caps : route::Caps{};
    }

    route::Path resolvePath(route::Request request) noexcept {
        Device* shared = device();
        if (shared == nullptr) {
            return route::Path::None;
        }
        const route::Path selected = route::choose(request, shared->caps);
        if (selected == route::Path::None) {
            // A forced path that cannot run keeps its own name in the reason:
            // the gate must never read "classic" after asking for "dynamic".
            const route::Path requested = request == route::Request::Classic ? route::Path::Classic : route::Path::Dynamic;
            char version[16];
            char text[320];

            apiVersionText(version, sizeof(version));
            std::snprintf(
                text,
                sizeof(text),
                "vulkan: CX_VK_PATH=%s cannot run on this device (Vulkan %s): %s: SKIP",
                route::requestName(request),
                version,
                route::unsupportedReason(requested, shared->caps)
            );
            explainText(text);
        }

        return selected;
    }

    route::Path resolvePath() noexcept {
        route::Request request = route::Request::Auto;
        if (!route::requestFromEnvironment(request)) {
            char text[256];
            std::snprintf(text, sizeof(text), "vulkan: CX_VK_PATH=%s is not a path (use classic, dynamic or auto): SKIP", std::getenv("CX_VK_PATH"));
            explainText(text);

            return route::Path::None;
        }

        return resolvePath(request);
    }

    void apiVersionText(char* out, size_t size) noexcept {
        Device* shared = device();

        if (out == nullptr || size == 0) {
            return;
        }

        if (shared == nullptr) {
            out[0] = '\0';

            return;
        }

        route::formatApiVersion(shared->apiVersion, out, size);
    }

    void featureText(route::Path path, char* out, size_t size) noexcept {
        if (out == nullptr || size == 0) {
            return;
        }

        out[0] = '\0';

        Device* shared = device();
        route::Caps caps = shared != nullptr ? shared->caps : route::Caps{};
        // Report what can actually be recorded: a device that advertises push
        // descriptors whose entry point the loader failed to resolve falls back
        // to an ordinary descriptor set, and the line has to say so.
        if (path == route::Path::Dynamic && caps.pushDescriptors && api().missingEntrypoint(route::Path::Dynamic, true) != nullptr) {
            caps.pushDescriptors = false;
        }
        route::formatFeatures(path, caps, out, size);
    }

    u32 memoryTypeFor(u32 typeBits, VkMemoryPropertyFlags properties) noexcept {
        const Device* shared = device();
        if (shared == nullptr) {
            return VK_MAX_MEMORY_TYPES;
        }
        for (u32 i = 0; i < shared->memory.memoryTypeCount; ++i) {
            const bool wanted = (typeBits & (1u << i)) != 0u;
            const bool fits = (shared->memory.memoryTypes[i].propertyFlags & properties) == properties;
            if (wanted && fits) {
                return i;
            }
        }

        return VK_MAX_MEMORY_TYPES;
    }

    bool succeed(VkResult result, char const* what) noexcept {
        if (result == VK_SUCCESS) {
            return true;
        }
        explain(what, result);

        return false;
    }
#endif
}
