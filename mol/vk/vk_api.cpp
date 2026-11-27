#include <mol/vk/vk_api.h>

#include <std/sys/types.h>

#include <cstdio>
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

        // Creates the process-wide device. Every step names its own failure, so
        // `unavailableReason()` is a usable SKIP line for the gate.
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
            // Dynamic rendering needs 1.3; the ICD this project targets (lavapipe,
            // dzn) is 1.3+. An older loader/ICD is a documented SKIP, not a crash.
            if (VK_API_VERSION_MAJOR(loaderVersion) < 1 || (VK_API_VERSION_MAJOR(loaderVersion) == 1 && VK_API_VERSION_MINOR(loaderVersion) < 1)) {
                explainText("vulkan: the loader is older than 1.1: SKIP");

                return false;
            }
            // The instance asks for 1.1: an ICD behind WSL interop reports a
            // Vulkan 1.2 device, and the renderer's render pass works on 1.0.
            const u32 apiVersion = VK_API_VERSION_1_1;

            VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
            application.pApplicationName = "cxmol";
            application.applicationVersion = 1;
            application.pEngineName = "mol";
            application.apiVersion = apiVersion;

            VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
            instanceInfo.pApplicationInfo = &application;
            // No layers, no extensions: an offscreen target needs neither a
            // surface nor a debug messenger, which is what keeps the gate headless.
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

                const float priority = 1.0f;
                VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
                queueInfo.queueFamilyIndex = chosen;
                queueInfo.queueCount = 1;
                queueInfo.pQueuePriorities = &priority;

                VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
                deviceInfo.queueCreateInfoCount = 1;
                deviceInfo.pQueueCreateInfos = &queueInfo;
                // No features, no extensions: dynamic rendering is core 1.3 and
                // the pipeline uses nothing else.
                VkDevice logical = VK_NULL_HANDLE;
                if (!succeed(table.CreateDevice(physicals[i], &deviceInfo, nullptr, &logical), "vkCreateDevice")) {
                    continue;
                }

                sharedDevice.instance = instance;
                sharedDevice.physical = physicals[i];
                sharedDevice.device = logical;
                sharedDevice.queueFamily = chosen;
                sharedDevice.apiVersion = properties.apiVersion;
                table.GetPhysicalDeviceMemoryProperties(physicals[i], &sharedDevice.memory);
                std::snprintf(sharedDevice.name, sizeof(sharedDevice.name), "%s", properties.deviceName);

                table.GetDeviceQueue(logical, chosen, 0, &sharedDevice.queue);

                VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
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

        CreateFence = reinterpret_cast<PFN_vkCreateFence>(resolve("vkCreateFence"));
        DestroyFence = reinterpret_cast<PFN_vkDestroyFence>(resolve("vkDestroyFence"));
        ResetFences = reinterpret_cast<PFN_vkResetFences>(resolve("vkResetFences"));
        WaitForFences = reinterpret_cast<PFN_vkWaitForFences>(resolve("vkWaitForFences"));
        QueueSubmit = reinterpret_cast<PFN_vkQueueSubmit>(resolve("vkQueueSubmit"));
        QueueWaitIdle = reinterpret_cast<PFN_vkQueueWaitIdle>(resolve("vkQueueWaitIdle"));

        return valid() && DestroyImageView != nullptr && CreateShaderModule != nullptr && QueueSubmit != nullptr;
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
