#pragma once

#include <std/sys/types.h>

// Which of the two Vulkan paths a frame is recorded with, decided from what the
// device advertises rather than from the platform.
//
// `Classic` is the B11 path: `vkCreateRenderPass` + `VkFramebuffer` +
// `vkQueueSubmit`, 1.0-era and therefore valid on the Vulkan 1.2 device behind
// WSL interop (dzn). `Dynamic` is the modern one: `vkCmdBeginRendering` and
// `vkCmdEndRendering` instead of a render pass and a framebuffer,
// `VkPipelineRenderingCreateInfo` instead of `renderPass` in the pipeline, and
// `vkCmdPipelineBarrier2` + `vkQueueSubmit2` for the layout transitions dynamic
// rendering does not perform implicitly. It needs Vulkan 1.3 core (dynamic
// rendering + synchronization2) or 1.2 with `VK_KHR_dynamic_rendering` and
// `VK_KHR_synchronization2`.
//
// This header deliberately names no Vulkan type: the decision, its entry point
// table and its report strings compile and are tested on hosts without the
// Vulkan headers, so the choice is covered everywhere instead of only where a
// driver happens to exist (GPU tests then SKIP honestly). The backend itself
// (`vk_api`, `offscreen`, `renderer`) stays header-guarded.
namespace cx::vk::route {
    enum class Path {
        // No path can run: the caller reports `unsupportedReason()` instead of
        // recording a frame.
        None,
        // Render pass + framebuffer + `vkQueueSubmit`.
        Classic,
        // Dynamic rendering + synchronization2 (explicit transitions) +
        // `vkQueueSubmit2`.
        Dynamic,
    };

    // What the caller asks for: `Auto` lets the caps decide, the other two are
    // the `CX_VK_PATH` spellings a gate uses to compare both paths on one
    // device.
    enum class Request {
        Auto,
        Classic,
        Dynamic,
    };

    // What the physical device and the loader actually advertise. Filled by
    // `vk_api.cpp` and faked by the tests, which is what keeps the decision
    // testable on a machine with no ICD.
    struct Caps {
        // `VkPhysicalDeviceProperties::apiVersion`.
        u32 apiVersion = 0;
        // `VkPhysicalDeviceVulkan13Features::dynamicRendering` (1.3+).
        bool coreDynamicRendering = false;
        // `VkPhysicalDeviceVulkan13Features::synchronization2` (1.3+).
        bool coreSynchronization2 = false;
        // `VK_KHR_dynamic_rendering` advertised (and enabled on the device).
        bool khrDynamicRendering = false;
        // `VK_KHR_synchronization2` advertised (and enabled on the device).
        bool khrSynchronization2 = false;
        // `VK_KHR_push_descriptor` advertised, or the 1.4 core feature.
        bool pushDescriptors = false;
    };

    // The entry points each path needs beyond the shared ones. `vk_api.cpp`
    // resolves them and checks `missingEntrypoint()` before a path is used;
    // the tests feed fake tables to prove the check has no gap.
    struct Entrypoints {
        void const* beginRendering = nullptr;
        void const* endRendering = nullptr;
        void const* pipelineBarrier2 = nullptr;
        void const* queueSubmit2 = nullptr;
        void const* pushDescriptorSet = nullptr;
        void const* createRenderPass = nullptr;
        void const* createFramebuffer = nullptr;
        void const* beginRenderPass = nullptr;
        void const* endRenderPass = nullptr;
    };

    // "none", "classic", "dynamic".
    char const* pathName(Path path) noexcept;

    // "auto", "classic", "dynamic".
    char const* requestName(Request request) noexcept;

    // Parses one `CX_VK_PATH` spelling. An empty or null string is `Auto`;
    // false when the text names no path, so a typo is reported instead of
    // silently running the other path.
    bool parseRequest(char const* text, Request& out) noexcept;

    // Reads `CX_VK_PATH`; unset is `Auto`. false when the value is not a path
    // spelling (the caller prints it as the reason the backend stayed inert).
    bool requestFromEnvironment(Request& out) noexcept;

    // True when the device advertises what `path` needs. A classic path needs
    // only a real API version (the render pass is Vulkan 1.0).
    bool supported(Path path, Caps const& caps) noexcept;

    // The path `request` selects on this device. `Auto` is modern when the
    // device can record one — 1.3 core dynamic rendering + synchronization2,
    // or 1.2 with both KHR extensions — and classic otherwise. A forced path
    // that the device cannot run is `None`: a gate asking for the modern path
    // on a 1.2 driver gets an honest SKIP, never a silent fallback.
    Path choose(Request request, Caps const& caps) noexcept;

    // Why `path` cannot run on `caps`; nullptr when it can. Static storage.
    char const* unsupportedReason(Path path, Caps const& caps) noexcept;

    // The first entry point `path` still needs but the table lacks, by Vulkan
    // name; nullptr when the table is complete. `pushDescriptors` is a
    // parameter because the modern path only needs a push-descriptor entry
    // point when it actually uses push descriptors.
    char const* missingEntrypoint(Path path, Entrypoints const& table, bool pushDescriptors) noexcept;

    // "1.4.309" from a Vulkan API version word (7/10/12 bits, no header
    // needed). Always null-terminated; an empty capacity writes nothing.
    void formatApiVersion(u32 apiVersion, char* out, size_t capacity) noexcept;

    // The features the chosen path uses, in a fixed order:
    // "dynamicRendering,sync2[,pushDescriptors]" for the modern path,
    // "renderPass,framebuffer" for the classic one, "" for None. This is the
    // `vk_features=` field of the gate line: it names what ran, not what the
    // driver could have offered.
    void formatFeatures(Path path, Caps const& caps, char* out, size_t capacity) noexcept;
}
