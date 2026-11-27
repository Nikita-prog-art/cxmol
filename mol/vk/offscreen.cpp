#include <mol/vk/offscreen.h>

#include <std/sys/types.h>

#include <cstdio>
#include <cstring>

#if CX_VK_COMPILED_IN
namespace cx::vk {
    namespace {
        char offscreenReason[256] = "vk: not initialised";

        bool fail(char const* text) noexcept {
            std::snprintf(offscreenReason, sizeof(offscreenReason), "%s", text);

            return false;
        }

        // One layout for the whole backend: RGBA8, straight alpha, no sRGB
        // transfer function. That is what the CPU rasterizer produces and what the
        // GL offscreen FBO (GL_RGBA8) stores, so neither a compare nor a readback
        // needs a conversion. (An sRGB attachment would make the blend happen in
        // linear space and every antialiased edge would differ from the CPU.)
        constexpr VkFormat targetFormat = VK_FORMAT_R8G8B8A8_UNORM;

        VkImageMemoryBarrier imageBarrier(VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess, VkAccessFlags dstAccess) noexcept {
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.oldLayout = from;
            barrier.newLayout = to;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = image;
            barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            barrier.subresourceRange.baseMipLevel = 0;
            barrier.subresourceRange.levelCount = 1;
            barrier.subresourceRange.baseArrayLayer = 0;
            barrier.subresourceRange.layerCount = 1;
            barrier.srcAccessMask = srcAccess;
            barrier.dstAccessMask = dstAccess;

            return barrier;
        }
    }

    struct OffscreenTarget::Impl {
        Device* shared = nullptr;
        i32 width = 0;
        i32 height = 0;
        cx::Color clear{0, 0, 0, 255};

        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory imageMemory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkRenderPass renderPass = VK_NULL_HANDLE;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;

        VkBuffer readback = VK_NULL_HANDLE;
        VkDeviceMemory readbackMemory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        VkDeviceSize readbackBytes = 0;

        VkCommandBuffer commands = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;

        bool frameOpen = false;
        bool passOpen = false;

        bool idle() noexcept {
            return shared == nullptr || api().QueueWaitIdle(shared->queue) == VK_SUCCESS;
        }

        void destroyFramebuffer() noexcept {
            if (framebuffer != VK_NULL_HANDLE) {
                api().DestroyFramebuffer(shared->device, framebuffer, nullptr);
                framebuffer = VK_NULL_HANDLE;
            }
        }

        void destroyRenderPass() noexcept {
            if (renderPass != VK_NULL_HANDLE) {
                api().DestroyRenderPass(shared->device, renderPass, nullptr);
                renderPass = VK_NULL_HANDLE;
            }
        }

        // Format, samples and layouts only: an extent change keeps this object, so
        // a graphics pipeline created against it survives a resize.
        bool createRenderPass() noexcept {
            VkAttachmentDescription attachment{};
            attachment.format = targetFormat;
            attachment.samples = VK_SAMPLE_COUNT_1_BIT;
            attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            attachment.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

            VkAttachmentReference reference{};
            reference.attachment = 0;
            reference.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

            VkSubpassDescription subpass{};
            subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            subpass.colorAttachmentCount = 1;
            subpass.pColorAttachments = &reference;

            // Glyph-atlas copies are recorded before the pass and read by the
            // fragment shader inside it; the colour pass then feeds the readback
            // copy. Two dependencies express exactly that, and no more.
            VkSubpassDependency dependencies[2] = {};
            dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
            dependencies[0].dstSubpass = 0;
            dependencies[0].srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
            dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            dependencies[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            dependencies[1].srcSubpass = 0;
            dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
            dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            dependencies[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
            dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            dependencies[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

            VkRenderPassCreateInfo passInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
            passInfo.attachmentCount = 1;
            passInfo.pAttachments = &attachment;
            passInfo.subpassCount = 1;
            passInfo.pSubpasses = &subpass;
            passInfo.dependencyCount = 2;
            passInfo.pDependencies = dependencies;
            if (!succeed(api().CreateRenderPass(shared->device, &passInfo, nullptr, &renderPass), "vkCreateRenderPass")) {
                return fail(unavailableReason());
            }

            return true;
        }

        void destroyImage() noexcept {
            Api& table = api();
            if (mapped != nullptr && readbackMemory != VK_NULL_HANDLE) {
                table.UnmapMemory(shared->device, readbackMemory);
                mapped = nullptr;
            }
            if (readback != VK_NULL_HANDLE) {
                table.DestroyBuffer(shared->device, readback, nullptr);
                readback = VK_NULL_HANDLE;
            }
            if (readbackMemory != VK_NULL_HANDLE) {
                table.FreeMemory(shared->device, readbackMemory, nullptr);
                readbackMemory = VK_NULL_HANDLE;
            }
            if (view != VK_NULL_HANDLE) {
                table.DestroyImageView(shared->device, view, nullptr);
                view = VK_NULL_HANDLE;
            }
            if (image != VK_NULL_HANDLE) {
                table.DestroyImage(shared->device, image, nullptr);
                image = VK_NULL_HANDLE;
            }
            if (imageMemory != VK_NULL_HANDLE) {
                table.FreeMemory(shared->device, imageMemory, nullptr);
                imageMemory = VK_NULL_HANDLE;
            }
            readbackBytes = 0;
        }

        bool createImage(i32 newWidth, i32 newHeight) noexcept {
            Api& table = api();
            const VkDevice device = shared->device;

            VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            imageInfo.imageType = VK_IMAGE_TYPE_2D;
            imageInfo.format = targetFormat;
            imageInfo.extent = VkExtent3D{static_cast<u32>(newWidth), static_cast<u32>(newHeight), 1};
            imageInfo.mipLevels = 1;
            imageInfo.arrayLayers = 1;
            imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
            imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
            imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            if (!succeed(table.CreateImage(device, &imageInfo, nullptr, &image), "vkCreateImage")) {
                return fail(unavailableReason());
            }

            VkMemoryRequirements requirements{};
            table.GetImageMemoryRequirements(device, image, &requirements);
            const u32 type = memoryTypeFor(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (type == VK_MAX_MEMORY_TYPES) {
                return fail("vk: no DEVICE_LOCAL memory type for the colour image");
            }

            VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocation.allocationSize = requirements.size;
            allocation.memoryTypeIndex = type;
            if (!succeed(table.AllocateMemory(device, &allocation, nullptr, &imageMemory), "vkAllocateMemory(colour)")) {
                return fail(unavailableReason());
            }
            if (!succeed(table.BindImageMemory(device, image, imageMemory, 0), "vkBindImageMemory")) {
                return fail(unavailableReason());
            }

            VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            viewInfo.image = image;
            viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
            viewInfo.format = targetFormat;
            viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            viewInfo.subresourceRange.baseMipLevel = 0;
            viewInfo.subresourceRange.levelCount = 1;
            viewInfo.subresourceRange.baseArrayLayer = 0;
            viewInfo.subresourceRange.layerCount = 1;
            if (!succeed(table.CreateImageView(device, &viewInfo, nullptr, &view), "vkCreateImageView")) {
                return fail(unavailableReason());
            }

            // The readback buffer is mapped once and read after every frame, so the
            // host side of a comparison is a plain pointer: no copy, no swizzle.
            readbackBytes = static_cast<VkDeviceSize>(newWidth) * static_cast<VkDeviceSize>(newHeight) * 4u;
            VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bufferInfo.size = readbackBytes;
            bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            if (!succeed(table.CreateBuffer(device, &bufferInfo, nullptr, &readback), "vkCreateBuffer(readback)")) {
                return fail(unavailableReason());
            }

            VkMemoryRequirements bufferRequirements{};
            table.GetBufferMemoryRequirements(device, readback, &bufferRequirements);
            const u32 bufferType = memoryTypeFor(bufferRequirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            if (bufferType == VK_MAX_MEMORY_TYPES) {
                return fail("vk: no HOST_VISIBLE|HOST_COHERENT memory type for the readback buffer");
            }
            VkMemoryAllocateInfo bufferAllocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            bufferAllocation.allocationSize = bufferRequirements.size;
            bufferAllocation.memoryTypeIndex = bufferType;
            if (!succeed(table.AllocateMemory(device, &bufferAllocation, nullptr, &readbackMemory), "vkAllocateMemory(readback)")) {
                return fail(unavailableReason());
            }
            if (!succeed(table.BindBufferMemory(device, readback, readbackMemory, 0), "vkBindBufferMemory")) {
                return fail(unavailableReason());
            }
            if (!succeed(table.MapMemory(device, readbackMemory, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory")) {
                return fail(unavailableReason());
            }

            VkFramebufferCreateInfo framebufferInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            framebufferInfo.renderPass = renderPass;
            framebufferInfo.attachmentCount = 1;
            framebufferInfo.pAttachments = &view;
            framebufferInfo.width = static_cast<u32>(newWidth);
            framebufferInfo.height = static_cast<u32>(newHeight);
            framebufferInfo.layers = 1;
            if (!succeed(table.CreateFramebuffer(device, &framebufferInfo, nullptr, &framebuffer), "vkCreateFramebuffer")) {
                return fail(unavailableReason());
            }

            width = newWidth;
            height = newHeight;

            return true;
        }
    };

    OffscreenTarget::OffscreenTarget() noexcept: impl_(new Impl()) {}

    OffscreenTarget::~OffscreenTarget() noexcept {
        if (impl_ == nullptr) {
            return;
        }
        if (impl_->shared != nullptr) {
            Api& table = api();
            impl_->idle();
            impl_->destroyFramebuffer();
            impl_->destroyImage();
            impl_->destroyRenderPass();
            if (impl_->fence != VK_NULL_HANDLE) {
                table.DestroyFence(impl_->shared->device, impl_->fence, nullptr);
                impl_->fence = VK_NULL_HANDLE;
            }
            if (impl_->commands != VK_NULL_HANDLE) {
                table.FreeCommandBuffers(impl_->shared->device, impl_->shared->commandPool, 1, &impl_->commands);
                impl_->commands = VK_NULL_HANDLE;
            }
        }
        delete impl_;
    }

    bool OffscreenTarget::init(i32 width, i32 height) noexcept {
        impl_->shared = device();
        if (impl_->shared == nullptr) {
            return fail(unavailableReason());
        }
        if (width <= 0 || height <= 0) {
            return fail("vk: the target extent must be positive");
        }

        Api& table = api();
        const VkDevice deviceHandle = impl_->shared->device;

        VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        commandInfo.commandPool = impl_->shared->commandPool;
        commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        commandInfo.commandBufferCount = 1;
        if (!succeed(table.AllocateCommandBuffers(deviceHandle, &commandInfo, &impl_->commands), "vkAllocateCommandBuffers")) {
            return fail(unavailableReason());
        }

        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (!succeed(table.CreateFence(deviceHandle, &fenceInfo, nullptr, &impl_->fence), "vkCreateFence")) {
            return fail(unavailableReason());
        }

        if (!impl_->createRenderPass()) {
            return false;
        }
        if (!impl_->createImage(width, height)) {
            return false;
        }
        offscreenReason[0] = '\0';

        return true;
    }

    bool OffscreenTarget::valid() const noexcept {
        return impl_ != nullptr && impl_->image != VK_NULL_HANDLE && impl_->commands != VK_NULL_HANDLE;
    }

    void OffscreenTarget::resize(i32 width, i32 height) noexcept {
        if (!valid() || width <= 0 || height <= 0) {
            return;
        }
        if (width == impl_->width && height == impl_->height) {
            return;
        }
        // The render pass (and with it every pipeline built against it) survives a
        // resize: only the image, its view, the framebuffer and the readback buffer
        // depend on the extent.
        impl_->idle();
        impl_->destroyFramebuffer();
        impl_->destroyImage();
        impl_->createImage(width, height);
    }

    i32 OffscreenTarget::width() const noexcept {
        return impl_->width;
    }

    i32 OffscreenTarget::height() const noexcept {
        return impl_->height;
    }

    bool OffscreenTarget::begin() noexcept {
        return valid();
    }

    void OffscreenTarget::present(cx::Rect) noexcept {}

    void OffscreenTarget::swap() noexcept {}

    void OffscreenTarget::setClearColor(cx::Color color) noexcept {
        impl_->clear = color;
    }

    cx::Color OffscreenTarget::clearColor() const noexcept {
        return impl_->clear;
    }

    VkCommandBuffer OffscreenTarget::beginFrame() noexcept {
        if (!valid() || impl_->frameOpen) {
            return VK_NULL_HANDLE;
        }
        Api& table = api();
        table.ResetCommandBuffer(impl_->commands, 0);

        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (!succeed(table.BeginCommandBuffer(impl_->commands, &begin), "vkBeginCommandBuffer")) {
            return VK_NULL_HANDLE;
        }
        impl_->frameOpen = true;

        return impl_->commands;
    }

    void OffscreenTarget::beginPass() noexcept {
        if (!impl_->frameOpen || impl_->passOpen) {
            return;
        }
        VkClearValue clear{};
        clear.color.float32[0] = static_cast<float>(impl_->clear.r) / 255.0f;
        clear.color.float32[1] = static_cast<float>(impl_->clear.g) / 255.0f;
        clear.color.float32[2] = static_cast<float>(impl_->clear.b) / 255.0f;
        clear.color.float32[3] = static_cast<float>(impl_->clear.a) / 255.0f;

        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass = impl_->renderPass;
        begin.framebuffer = impl_->framebuffer;
        begin.renderArea.offset = VkOffset2D{0, 0};
        begin.renderArea.extent = VkExtent2D{static_cast<u32>(impl_->width), static_cast<u32>(impl_->height)};
        begin.clearValueCount = 1;
        begin.pClearValues = &clear;
        api().CmdBeginRenderPass(impl_->commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
        impl_->passOpen = true;
    }

    void OffscreenTarget::endPass() noexcept {
        if (!impl_->frameOpen) {
            return;
        }
        Api& table = api();
        if (impl_->passOpen) {
            table.CmdEndRenderPass(impl_->commands);
            impl_->passOpen = false;
        }

        // The render pass left the image in TRANSFER_SRC_OPTIMAL (its finalLayout),
        // so the readback copy needs no barrier of its own.
        VkBufferImageCopy region{};
        region.bufferOffset = 0;
        // Tight rows: the image's own row pitch, which is what the CPU side expects.
        region.bufferRowLength = 0;
        region.bufferImageHeight = 0;
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel = 0;
        region.imageSubresource.baseArrayLayer = 0;
        region.imageSubresource.layerCount = 1;
        region.imageOffset = VkOffset3D{0, 0, 0};
        region.imageExtent = VkExtent3D{static_cast<u32>(impl_->width), static_cast<u32>(impl_->height), 1};
        table.CmdCopyImageToBuffer(impl_->commands, impl_->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, impl_->readback, 1, &region);

        // Make the copy visible to the host before the fence signals.
        VkBufferMemoryBarrier bufferBarrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        bufferBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        bufferBarrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        bufferBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bufferBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bufferBarrier.buffer = impl_->readback;
        bufferBarrier.offset = 0;
        bufferBarrier.size = VK_WHOLE_SIZE;
        table.CmdPipelineBarrier(
            impl_->commands,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_HOST_BIT,
            0,
            0,
            nullptr,
            1,
            &bufferBarrier,
            0,
            nullptr
        );

        table.EndCommandBuffer(impl_->commands);
        impl_->frameOpen = false;

        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &impl_->commands;
        table.ResetFences(impl_->shared->device, 1, &impl_->fence);
        if (!succeed(table.QueueSubmit(impl_->shared->queue, 1, &submit, impl_->fence), "vkQueueSubmit")) {
            return;
        }
        // Blocking submit: a headless frame's pixels must be readable when draw()
        // returns, which is also what makes the readback deterministic.
        succeed(table.WaitForFences(impl_->shared->device, 1, &impl_->fence, VK_TRUE, UINT64_MAX), "vkWaitForFences");
    }

    VkImage OffscreenTarget::image() const noexcept {
        return impl_->image;
    }

    VkImageView OffscreenTarget::view() const noexcept {
        return impl_->view;
    }

    VkRenderPass OffscreenTarget::renderPass() const noexcept {
        return impl_->renderPass;
    }

    VkFormat OffscreenTarget::colorFormat() const noexcept {
        return targetFormat;
    }

    VkExtent2D OffscreenTarget::extent() const noexcept {
        return VkExtent2D{static_cast<u32>(impl_->width), static_cast<u32>(impl_->height)};
    }

    u8 const* OffscreenTarget::pixels() const noexcept {
        return static_cast<u8 const*>(impl_->mapped);
    }

    cx::Color OffscreenTarget::pixel(i32 x, i32 y) const noexcept {
        if (impl_->mapped == nullptr || x < 0 || y < 0 || x >= impl_->width || y >= impl_->height) {
            return cx::Color{0, 0, 0, 0};
        }
        const u8* row = static_cast<u8 const*>(impl_->mapped) + static_cast<size_t>(y) * static_cast<size_t>(impl_->width) * 4u;
        const u8* texel = row + static_cast<size_t>(x) * 4u;

        return cx::Color{texel[0], texel[1], texel[2], texel[3]};
    }

    char const* OffscreenTarget::reason() const noexcept {
        return offscreenReason;
    }
}
#endif
