#include <mol/vk/vk_path.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

// The API version word is packed 7/10/12 bits by the Vulkan headers, but this
// file may not include them, so the packing is spelled here once. Comparing the
// words directly is valid because the fields are ordered most significant
// first.
namespace cx::vk::route {
    namespace {
        constexpr u32 versionWord(u32 major, u32 minor, u32 patch = 0u) noexcept {
            return (major << 22) | (minor << 12) | patch;
        }

        constexpr u32 apiVersion1_2 = versionWord(1, 2);
        constexpr u32 apiVersion1_3 = versionWord(1, 3);

        void copyText(char* out, size_t capacity, char const* text) noexcept {
            if (capacity == 0u) {
                return;
            }
            std::snprintf(out, capacity, "%s", text);
        }
    }

    char const* pathName(Path path) noexcept {
        switch (path) {
            case Path::Classic:
                return "classic";
            case Path::Dynamic:
                return "dynamic";
            default:
                return "none";
        }
    }

    char const* requestName(Request request) noexcept {
        switch (request) {
            case Request::Classic:
                return "classic";
            case Request::Dynamic:
                return "dynamic";
            default:
                return "auto";
        }
    }

    bool parseRequest(char const* text, Request& out) noexcept {
        // Only the exact spellings count: a gate that says "modern" or
        // "CLASSIC" asked for no path this backend knows, and pretending it did
        // would make the log claim something that never ran.
        if (text == nullptr || text[0] == '\0' || std::strcmp(text, "auto") == 0) {
            out = Request::Auto;

            return true;
        }
        if (std::strcmp(text, "classic") == 0) {
            out = Request::Classic;

            return true;
        }
        if (std::strcmp(text, "dynamic") == 0) {
            out = Request::Dynamic;

            return true;
        }

        return false;
    }

    bool requestFromEnvironment(Request& out) noexcept {
        // getenv is the portable spelling (mingw's CRT has it too) and the gate
        // sets it per process, so it is read once per target rather than per
        // frame.
        return parseRequest(std::getenv("CX_VK_PATH"), out);
    }

    bool supported(Path path, Caps const& caps) noexcept {
        if (caps.apiVersion == 0u) {
            return false;
        }
        switch (path) {
            case Path::Classic:
                // The render pass path is Vulkan 1.0: every device has it.
                return true;
            case Path::Dynamic: {
                // Core 1.3, or 1.2 with both extensions — dzn is 1.2 and has
                // neither, which is exactly why the classic path stays.
                const bool core = caps.apiVersion >= apiVersion1_3 && caps.coreDynamicRendering && caps.coreSynchronization2;
                const bool extensions = caps.apiVersion >= apiVersion1_2 && caps.khrDynamicRendering && caps.khrSynchronization2;

                return core || extensions;
            }
            default:
                return false;
        }
    }

    Path choose(Request request, Caps const& caps) noexcept {
        switch (request) {
            case Request::Classic:
                return supported(Path::Classic, caps) ? Path::Classic : Path::None;
            case Request::Dynamic:
                return supported(Path::Dynamic, caps) ? Path::Dynamic : Path::None;
            default:
                // Auto: modern where the device can record one, classic
                // everywhere else. A forced choice never falls back.
                if (supported(Path::Dynamic, caps)) {
                    return Path::Dynamic;
                }

                return supported(Path::Classic, caps) ? Path::Classic : Path::None;
        }
    }

    char const* unsupportedReason(Path path, Caps const& caps) noexcept {
        if (supported(path, caps)) {
            return nullptr;
        }
        if (caps.apiVersion == 0u) {
            return "no Vulkan device";
        }
        if (path == Path::Dynamic) {
            return "dynamic rendering + synchronization2 need Vulkan 1.3, or 1.2 with VK_KHR_dynamic_rendering + VK_KHR_synchronization2";
        }

        return "no Vulkan path";
    }

    char const* missingEntrypoint(Path path, Entrypoints const& table, bool pushDescriptors) noexcept {
        switch (path) {
            case Path::Classic:
                if (table.createRenderPass == nullptr) {
                    return "vkCreateRenderPass";
                }
                if (table.createFramebuffer == nullptr) {
                    return "vkCreateFramebuffer";
                }
                if (table.beginRenderPass == nullptr) {
                    return "vkCmdBeginRenderPass";
                }
                if (table.endRenderPass == nullptr) {
                    return "vkCmdEndRenderPass";
                }

                return nullptr;
            case Path::Dynamic:
                if (table.beginRendering == nullptr) {
                    return "vkCmdBeginRendering";
                }
                if (table.endRendering == nullptr) {
                    return "vkCmdEndRendering";
                }
                if (table.pipelineBarrier2 == nullptr) {
                    return "vkCmdPipelineBarrier2";
                }
                if (table.queueSubmit2 == nullptr) {
                    return "vkQueueSubmit2";
                }
                if (pushDescriptors && table.pushDescriptorSet == nullptr) {
                    return "vkCmdPushDescriptorSet";
                }

                return nullptr;
            default:
                return "no Vulkan path";
        }
    }

    void formatApiVersion(u32 apiVersion, char* out, size_t capacity) noexcept {
        if (capacity == 0u) {
            return;
        }
        const u32 major = (apiVersion >> 22) & 0x7fu;
        const u32 minor = (apiVersion >> 12) & 0x3ffu;
        const u32 patch = apiVersion & 0xfffu;
        std::snprintf(out, capacity, "%u.%u.%u", static_cast<unsigned>(major), static_cast<unsigned>(minor), static_cast<unsigned>(patch));
    }

    void formatFeatures(Path path, Caps const& caps, char* out, size_t capacity) noexcept {
        if (capacity == 0u) {
            return;
        }
        switch (path) {
            case Path::Dynamic:
                copyText(out, capacity, caps.pushDescriptors ? "dynamicRendering,sync2,pushDescriptors" : "dynamicRendering,sync2");
                break;
            case Path::Classic:
                copyText(out, capacity, "renderPass,framebuffer");
                break;
            default:
                out[0] = '\0';
                break;
        }
    }
}
