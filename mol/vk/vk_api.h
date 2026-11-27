#pragma once

#include <std/sys/types.h>

// Minimal Vulkan surface for the B11 renderer, on the same terms as mol/gl:
// no link dependency (the loader is opened at run time) and no hard header
// dependency (a host without the Vulkan headers, e.g. the mingw cross build,
// compiles this module out and the renderer reports SKIP).
//
// The Vulkan SDK headers are used when present — unlike GL 3.3 core, they are
// the only source of truth for the struct layouts, and a hand-declared copy is a
// silent ABI bug waiting to happen. `VK_NO_PROTOTYPES` keeps the module from
// linking libvulkan: every entry point is resolved through the loader, so a host
// with the headers and no ICD still runs, it just gets no device.
#if __has_include(<vulkan/vulkan_core.h>)
    #define CX_VK_COMPILED_IN 1
    #ifndef VK_NO_PROTOTYPES
        #define VK_NO_PROTOTYPES 1
    #endif
    #include <vulkan/vulkan_core.h>
#else
    #define CX_VK_COMPILED_IN 0
#endif

namespace cx::vk {
    // True when this build has the Vulkan headers at all.
    constexpr bool compiledIn() noexcept {
        return CX_VK_COMPILED_IN != 0;
    }

    // Human-readable reason the last device acquisition failed: no headers, no
    // loader, no ICD, an ICD without Vulkan 1.3, ... Static storage, never null,
    // so `todo --compare --vk` can print an honest SKIP line.
    char const* unavailableReason() noexcept;

#if CX_VK_COMPILED_IN
    // Every entry point the renderer uses, resolved once. Instance- and
    // device-level functions both come from vkGetInstanceProcAddr, which is the
    // portable way to reach device functions without linking the loader.
    struct Api {
        PFN_vkDestroyInstance DestroyInstance = nullptr;
        PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices = nullptr;
        PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties = nullptr;
        PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties = nullptr;
        PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties = nullptr;
        PFN_vkCreateDevice CreateDevice = nullptr;
        PFN_vkGetDeviceQueue GetDeviceQueue = nullptr;
        PFN_vkDestroyDevice DestroyDevice = nullptr;
        PFN_vkDeviceWaitIdle DeviceWaitIdle = nullptr;

        PFN_vkCreateImage CreateImage = nullptr;
        PFN_vkDestroyImage DestroyImage = nullptr;
        PFN_vkCreateImageView CreateImageView = nullptr;
        PFN_vkDestroyImageView DestroyImageView = nullptr;
        PFN_vkCreateBuffer CreateBuffer = nullptr;
        PFN_vkDestroyBuffer DestroyBuffer = nullptr;
        PFN_vkAllocateMemory AllocateMemory = nullptr;
        PFN_vkFreeMemory FreeMemory = nullptr;
        PFN_vkBindImageMemory BindImageMemory = nullptr;
        PFN_vkBindBufferMemory BindBufferMemory = nullptr;
        PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements = nullptr;
        PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements = nullptr;
        PFN_vkMapMemory MapMemory = nullptr;
        PFN_vkUnmapMemory UnmapMemory = nullptr;

        PFN_vkCreateShaderModule CreateShaderModule = nullptr;
        PFN_vkDestroyShaderModule DestroyShaderModule = nullptr;
        PFN_vkCreatePipelineLayout CreatePipelineLayout = nullptr;
        PFN_vkDestroyPipelineLayout DestroyPipelineLayout = nullptr;
        PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines = nullptr;
        PFN_vkDestroyPipeline DestroyPipeline = nullptr;
        PFN_vkCreateSampler CreateSampler = nullptr;
        PFN_vkDestroySampler DestroySampler = nullptr;

        PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout = nullptr;
        PFN_vkDestroyDescriptorSetLayout DestroyDescriptorSetLayout = nullptr;
        PFN_vkCreateDescriptorPool CreateDescriptorPool = nullptr;
        PFN_vkDestroyDescriptorPool DestroyDescriptorPool = nullptr;
        PFN_vkAllocateDescriptorSets AllocateDescriptorSets = nullptr;
        PFN_vkUpdateDescriptorSets UpdateDescriptorSets = nullptr;

        PFN_vkCreateCommandPool CreateCommandPool = nullptr;
        PFN_vkDestroyCommandPool DestroyCommandPool = nullptr;
        PFN_vkAllocateCommandBuffers AllocateCommandBuffers = nullptr;
        PFN_vkFreeCommandBuffers FreeCommandBuffers = nullptr;
        PFN_vkResetCommandBuffer ResetCommandBuffer = nullptr;
        PFN_vkBeginCommandBuffer BeginCommandBuffer = nullptr;
        PFN_vkEndCommandBuffer EndCommandBuffer = nullptr;

        PFN_vkCmdPipelineBarrier CmdPipelineBarrier = nullptr;
        PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage = nullptr;
        PFN_vkCmdCopyImageToBuffer CmdCopyImageToBuffer = nullptr;
        PFN_vkCmdBindPipeline CmdBindPipeline = nullptr;
        PFN_vkCmdBindDescriptorSets CmdBindDescriptorSets = nullptr;
        PFN_vkCmdBindVertexBuffers CmdBindVertexBuffers = nullptr;
        PFN_vkCmdBindIndexBuffer CmdBindIndexBuffer = nullptr;
        PFN_vkCmdSetViewport CmdSetViewport = nullptr;
        PFN_vkCmdSetScissor CmdSetScissor = nullptr;
        PFN_vkCmdDrawIndexed CmdDrawIndexed = nullptr;
        PFN_vkCmdPushConstants CmdPushConstants = nullptr;
        // Classic render pass + framebuffer, not VK_KHR_dynamic_rendering: the
        // Vulkan 1.2 device behind WSL interop (dzn) does not expose core 1.3
        // dynamic rendering, and this path is 1.0-era everywhere.
        PFN_vkCreateRenderPass CreateRenderPass = nullptr;
        PFN_vkDestroyRenderPass DestroyRenderPass = nullptr;
        PFN_vkCreateFramebuffer CreateFramebuffer = nullptr;
        PFN_vkDestroyFramebuffer DestroyFramebuffer = nullptr;
        PFN_vkCmdBeginRenderPass CmdBeginRenderPass = nullptr;
        PFN_vkCmdEndRenderPass CmdEndRenderPass = nullptr;
        PFN_vkCmdNextSubpass CmdNextSubpass = nullptr;
        PFN_vkCmdDraw CmdDraw = nullptr;
        PFN_vkCmdClearColorImage CmdClearColorImage = nullptr;

        PFN_vkCreateFence CreateFence = nullptr;
        PFN_vkDestroyFence DestroyFence = nullptr;
        PFN_vkResetFences ResetFences = nullptr;
        PFN_vkWaitForFences WaitForFences = nullptr;
        PFN_vkQueueSubmit QueueSubmit = nullptr;
        PFN_vkQueueWaitIdle QueueWaitIdle = nullptr;

        bool valid() const noexcept;

        // Resolves every pointer through `getInstanceProcAddr`; false when one is
        // missing (the renderer then stays inert instead of calling null).
        bool load(PFN_vkGetInstanceProcAddr getInstanceProcAddr, VkInstance instance) noexcept;
    };

    Api& api() noexcept;

    // Process-wide instance + physical device + device + graphics queue + command
    // pool. Created once on first use and kept for the lifetime of the process:
    // Vulkan teardown at exit costs more than it proves, and every offscreen
    // target in a process shares the device. `queueWaitIdle()` before any target
    // is destroyed is the caller's job (a target does it itself).
    struct Device {
        VkInstance instance = VK_NULL_HANDLE;
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        VkQueue queue = VK_NULL_HANDLE;
        VkCommandPool commandPool = VK_NULL_HANDLE;
        VkPhysicalDeviceMemoryProperties memory{};
        u32 queueFamily = 0;
        u32 apiVersion = 0;
        char name[256] = {};
    };

    // Never null on a host with a usable Vulkan 1.3 device; null otherwise, with
    // `unavailableReason()` set.
    Device* device() noexcept;

    // True when a device exists (and has been created).
    bool available() noexcept;

    // Picks the memory type index satisfying `properties` from a
    // VkMemoryRequirements bitmask; VK_MAX_MEMORY_TYPES when none matches.
    u32 memoryTypeFor(u32 typeBits, VkMemoryPropertyFlags properties) noexcept;

    // Records `result` in the reason slot; true when it is VK_SUCCESS. Used by
    // every creation path so a SKIP line names the Vulkan error, not "failed".
    bool succeed(VkResult result, char const* what) noexcept;
#endif
}
