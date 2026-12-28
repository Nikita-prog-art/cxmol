#include <mol/vk/renderer.h>

#include <std/alg/destruct.h>
#include <new>

#include <mol/render/scene.h>
#include <mol/vk/spv.h>

#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/sys/types.h>

#include <cstddef>
#include <cstdio>
#include <cstring>

#if CX_VK_COMPILED_IN
namespace cx::vk {
    namespace {
        char rendererReason[256] = "vk: not initialised";

        bool fail(char const* text) noexcept {
            std::snprintf(rendererReason, sizeof(rendererReason), "%s", text);

            return false;
        }

        // Host-visible, coherent and mapped for its whole life: a per-frame vertex
        // or index stream is a memcpy, not a staging copy plus a barrier.
        struct HostBuffer {
            VkBuffer buffer = VK_NULL_HANDLE;
            VkDeviceMemory memory = VK_NULL_HANDLE;
            void* mapped = nullptr;
            VkDeviceSize capacity = 0;

            void destroy(Device& device) noexcept {
                Api& table = api();
                if (mapped != nullptr) {
                    table.UnmapMemory(device.device, memory);
                    mapped = nullptr;
                }
                if (buffer != VK_NULL_HANDLE) {
                    table.DestroyBuffer(device.device, buffer, nullptr);
                    buffer = VK_NULL_HANDLE;
                }
                if (memory != VK_NULL_HANDLE) {
                    table.FreeMemory(device.device, memory, nullptr);
                    memory = VK_NULL_HANDLE;
                }
                capacity = 0;
            }

            // Grows to `bytes` (never shrinks): the high-water mark is kept so a
            // steady-state frame allocates nothing.
            bool ensure(Device& device, VkDeviceSize bytes, VkBufferUsageFlags usage) noexcept {
                if (bytes == 0 || bytes <= capacity) {
                    return true;
                }
                destroy(device);
                Api& table = api();

                VkBufferCreateInfo bufferInfo{};

                bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
                bufferInfo.size = bytes;
                bufferInfo.usage = usage;
                bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                if (!succeed(table.CreateBuffer(device.device, &bufferInfo, nullptr, &buffer), "vkCreateBuffer")) {
                    return false;
                }
                VkMemoryRequirements requirements{};
                table.GetBufferMemoryRequirements(device.device, buffer, &requirements);
                const u32 type = memoryTypeFor(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
                if (type == VK_MAX_MEMORY_TYPES) {
                    return fail("vk: no HOST_VISIBLE|HOST_COHERENT memory type for a stream buffer");
                }
                VkMemoryAllocateInfo allocation{};
                allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
                allocation.allocationSize = requirements.size;
                allocation.memoryTypeIndex = type;
                if (!succeed(table.AllocateMemory(device.device, &allocation, nullptr, &memory), "vkAllocateMemory(stream)")) {
                    return false;
                }
                if (!succeed(table.BindBufferMemory(device.device, buffer, memory, 0), "vkBindBufferMemory")) {
                    return false;
                }
                if (!succeed(table.MapMemory(device.device, memory, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory")) {
                    return false;
                }
                capacity = bytes;

                return true;
            }
        };

        struct PendingUpload {
            u32 x = 0;
            u32 y = 0;
            i32 width = 0;
            i32 height = 0;
            VkDeviceSize offset = 0;
        };
    }

    struct VkRenderer::Impl: public cx::render::GlyphSink {
        OffscreenTarget* target = nullptr;
        cx::render::SceneBuilder scene;

        i32 width = 0;
        i32 height = 0;
        u32 calls = 0;

        VkShaderModule vertexModule = VK_NULL_HANDLE;
        VkShaderModule fragmentModule = VK_NULL_HANDLE;
        VkPipelineLayout layout = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
        VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
        VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
        // The path this renderer records with, taken from its target: it is the
        // target that owns the image, the transitions and the submit.
        route::Path path = route::Path::Classic;
        // True on the modern path when the device has push descriptors: the
        // atlas is then bound through the command buffer instead of a
        // descriptor set that never changes.
        bool pushDescriptors = false;
        VkDescriptorImageInfo atlasDescriptor{};
        VkWriteDescriptorSet descriptorWrite{};

        VkImage atlas = VK_NULL_HANDLE;
        VkDeviceMemory atlasMemory = VK_NULL_HANDLE;
        VkImageView atlasView = VK_NULL_HANDLE;
        VkSampler sampler = VK_NULL_HANDLE;
        VkImageLayout atlasLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        HostBuffer vertices;
        HostBuffer indices;
        HostBuffer staging;

        stl::Buffer stagingBytes;
        stl::Vector<PendingUpload> uploads;

        Impl() noexcept: scene(this) {}

        void uploadGlyph(u32 x, u32 y, i32 glyphWidth, i32 glyphHeight, u8 const* mask) noexcept override {
            if (mask == nullptr || glyphWidth <= 0 || glyphHeight <= 0) {
                return;
            }
            const size_t bytes = static_cast<size_t>(glyphWidth) * static_cast<size_t>(glyphHeight);
            PendingUpload upload{};
            upload.x = x;
            upload.y = y;
            upload.width = glyphWidth;
            upload.height = glyphHeight;
            upload.offset = static_cast<VkDeviceSize>(stagingBytes.length());
            uploads.pushBack(upload);
            // Masks for one frame are packed back to back in one staging buffer;
            // the copies reference their offsets, so one memcpy per glyph and one
            // buffer for the whole frame.
            stagingBytes.append(mask, bytes);
        }

        void clearAtlas() noexcept override {
            // The image keeps its bytes: the CPU cache dropped its keys, so no UV
            // ever points at the stale slots again, exactly like the GL path.
        }
    };

    VkRenderer::VkRenderer() noexcept
        : VkRenderer(OwnPool{}) {
    }

    VkRenderer::VkRenderer(OwnPool) noexcept
        : ownedPool_(stl::ObjPool::fromMemory())
        , pool_(ownedPool_.mutPtr())
        , impl_(nullptr) {
        init();
    }

    VkRenderer::VkRenderer(stl::ObjPool* pool) noexcept
        : ownedPool_(pool)
        , pool_(pool)
        , impl_(nullptr) {
        init();
    }

    void VkRenderer::init() noexcept {
        impl_ = new (pool_->allocate(sizeof(Impl))) Impl();
    }

    VkRenderer::~VkRenderer() noexcept {
        if (impl_ == nullptr) {
            return;
        }
        if (impl_->target != nullptr && api().valid()) {
            Device* shared = cx::vk::device();
            if (shared != nullptr) {
                Api& table = api();
                table.DeviceWaitIdle(shared->device);
                if (impl_->pipeline != VK_NULL_HANDLE) {
                    table.DestroyPipeline(shared->device, impl_->pipeline, nullptr);
                }
                if (impl_->layout != VK_NULL_HANDLE) {
                    table.DestroyPipelineLayout(shared->device, impl_->layout, nullptr);
                }
                if (impl_->vertexModule != VK_NULL_HANDLE) {
                    table.DestroyShaderModule(shared->device, impl_->vertexModule, nullptr);
                }
                if (impl_->fragmentModule != VK_NULL_HANDLE) {
                    table.DestroyShaderModule(shared->device, impl_->fragmentModule, nullptr);
                }
                if (impl_->descriptorPool != VK_NULL_HANDLE) {
                    table.DestroyDescriptorPool(shared->device, impl_->descriptorPool, nullptr);
                }
                if (impl_->setLayout != VK_NULL_HANDLE) {
                    table.DestroyDescriptorSetLayout(shared->device, impl_->setLayout, nullptr);
                }
                if (impl_->sampler != VK_NULL_HANDLE) {
                    table.DestroySampler(shared->device, impl_->sampler, nullptr);
                }
                if (impl_->atlasView != VK_NULL_HANDLE) {
                    table.DestroyImageView(shared->device, impl_->atlasView, nullptr);
                }
                if (impl_->atlas != VK_NULL_HANDLE) {
                    table.DestroyImage(shared->device, impl_->atlas, nullptr);
                }
                if (impl_->atlasMemory != VK_NULL_HANDLE) {
                    table.FreeMemory(shared->device, impl_->atlasMemory, nullptr);
                }
                impl_->vertices.destroy(*shared);
                impl_->indices.destroy(*shared);
                impl_->staging.destroy(*shared);
            }
        }
        // The implementation owns GPU objects that must go while the context is
        // alive: its destructor runs here, the memory stays in the pool.
        if (impl_ != nullptr) {
            stl::destruct(impl_);
            impl_ = nullptr;
        }
    }

    bool VkRenderer::init(OffscreenTarget& target) noexcept {
        if (!target.valid()) {
            const char* why = target.reason();

            return fail(why != nullptr && why[0] != '\0' ? why : "vk: the target is not initialised");
        }
        if (spv::sceneVertexWordCount == 0u || spv::sceneFragmentWordCount == 0u) {
            return fail("vk: no SPIR-V in this build (glslangValidator was missing at build time): SKIP");
        }
        Device* shared = cx::vk::device();
        if (shared == nullptr) {
            return fail(unavailableReason());
        }
        impl_->target = &target;
        impl_->path = target.path();
        Api& table = api();
        const VkDevice device = shared->device;
        // Push descriptors are the modern path's way of binding the atlas: an
        // immutable descriptor written into the command buffer, so there is no
        // pool and no set to allocate. Without the extension (or on the classic
        // path, which keeps its 1.0-era descriptor set) the renderer falls back
        // to the ordinary set below.
        impl_->pushDescriptors = impl_->path == route::Path::Dynamic && shared->caps.pushDescriptors && table.supports(route::Path::Dynamic, true);

        VkShaderModuleCreateInfo vertexInfo{};

        vertexInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        vertexInfo.codeSize = static_cast<size_t>(spv::sceneVertexWordCount) * sizeof(u32);
        vertexInfo.pCode = spv::sceneVertex;
        if (!succeed(table.CreateShaderModule(device, &vertexInfo, nullptr, &impl_->vertexModule), "vkCreateShaderModule(vertex)")) {
            return fail(unavailableReason());
        }
        VkShaderModuleCreateInfo fragmentInfo{};
        fragmentInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        fragmentInfo.codeSize = static_cast<size_t>(spv::sceneFragmentWordCount) * sizeof(u32);
        fragmentInfo.pCode = spv::sceneFragment;
        if (!succeed(table.CreateShaderModule(device, &fragmentInfo, nullptr, &impl_->fragmentModule), "vkCreateShaderModule(fragment)")) {
            return fail(unavailableReason());
        }

        // The atlas: R8_UNORM, the same 1024x1024 the GL renderer allocates and the
        // scene builder packs into, sampled with a linear filter and clamped edges.
        VkImageCreateInfo atlasInfo{};
        atlasInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        atlasInfo.imageType = VK_IMAGE_TYPE_2D;
        atlasInfo.format = VK_FORMAT_R8_UNORM;
        atlasInfo.extent = VkExtent3D{impl_->scene.atlasSize(), impl_->scene.atlasSize(), 1};
        atlasInfo.mipLevels = 1;
        atlasInfo.arrayLayers = 1;
        atlasInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        atlasInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        atlasInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        atlasInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        atlasInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (!succeed(table.CreateImage(device, &atlasInfo, nullptr, &impl_->atlas), "vkCreateImage(atlas)")) {
            return fail(unavailableReason());
        }
        VkMemoryRequirements atlasRequirements{};
        table.GetImageMemoryRequirements(device, impl_->atlas, &atlasRequirements);
        const u32 atlasType = memoryTypeFor(atlasRequirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (atlasType == VK_MAX_MEMORY_TYPES) {
            return fail("vk: no DEVICE_LOCAL memory type for the glyph atlas");
        }
        VkMemoryAllocateInfo atlasAllocation{};
        atlasAllocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        atlasAllocation.allocationSize = atlasRequirements.size;
        atlasAllocation.memoryTypeIndex = atlasType;
        if (!succeed(table.AllocateMemory(device, &atlasAllocation, nullptr, &impl_->atlasMemory), "vkAllocateMemory(atlas)")) {
            return fail(unavailableReason());
        }
        if (!succeed(table.BindImageMemory(device, impl_->atlas, impl_->atlasMemory, 0), "vkBindImageMemory(atlas)")) {
            return fail(unavailableReason());
        }
        VkImageViewCreateInfo atlasViewInfo{};
        atlasViewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        atlasViewInfo.image = impl_->atlas;
        atlasViewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        atlasViewInfo.format = VK_FORMAT_R8_UNORM;
        atlasViewInfo.components = VkComponentMapping{VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R};
        atlasViewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        atlasViewInfo.subresourceRange.levelCount = 1;
        atlasViewInfo.subresourceRange.layerCount = 1;
        if (!succeed(table.CreateImageView(device, &atlasViewInfo, nullptr, &impl_->atlasView), "vkCreateImageView(atlas)")) {
            return fail(unavailableReason());
        }

        VkSamplerCreateInfo samplerInfo{};

        samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        samplerInfo.magFilter = VK_FILTER_LINEAR;
        samplerInfo.minFilter = VK_FILTER_LINEAR;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.minLod = 0.0f;
        samplerInfo.maxLod = 0.0f;
        samplerInfo.maxAnisotropy = 1.0f;
        samplerInfo.compareEnable = VK_FALSE;
        samplerInfo.unnormalizedCoordinates = VK_FALSE;
        if (!succeed(table.CreateSampler(device, &samplerInfo, nullptr, &impl_->sampler), "vkCreateSampler")) {
            return fail(unavailableReason());
        }

        VkDescriptorSetLayoutBinding binding{};
        binding.binding = 0;
        binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo setLayoutInfo{};
        setLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        setLayoutInfo.bindingCount = 1;
        setLayoutInfo.pBindings = &binding;
        if (impl_->pushDescriptors) {
            setLayoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
        }
        if (!succeed(table.CreateDescriptorSetLayout(device, &setLayoutInfo, nullptr, &impl_->setLayout), "vkCreateDescriptorSetLayout")) {
            return fail(unavailableReason());
        }

        impl_->atlasDescriptor.sampler = impl_->sampler;
        impl_->atlasDescriptor.imageView = impl_->atlasView;
        impl_->atlasDescriptor.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        impl_->descriptorWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        impl_->descriptorWrite.dstSet = VK_NULL_HANDLE;
        impl_->descriptorWrite.dstBinding = 0;
        impl_->descriptorWrite.descriptorCount = 1;
        impl_->descriptorWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        impl_->descriptorWrite.pImageInfo = &impl_->atlasDescriptor;

        if (!impl_->pushDescriptors) {
            VkDescriptorPoolSize poolSize{};
            poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            poolSize.descriptorCount = 1;
            VkDescriptorPoolCreateInfo poolInfo{};
            poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
            poolInfo.maxSets = 1;
            poolInfo.poolSizeCount = 1;
            poolInfo.pPoolSizes = &poolSize;
            if (!succeed(table.CreateDescriptorPool(device, &poolInfo, nullptr, &impl_->descriptorPool), "vkCreateDescriptorPool")) {
                return fail(unavailableReason());
            }
            VkDescriptorSetAllocateInfo setInfo{};
            setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            setInfo.descriptorPool = impl_->descriptorPool;
            setInfo.descriptorSetCount = 1;
            setInfo.pSetLayouts = &impl_->setLayout;
            if (!succeed(table.AllocateDescriptorSets(device, &setInfo, &impl_->descriptorSet), "vkAllocateDescriptorSets")) {
                return fail(unavailableReason());
            }

            VkWriteDescriptorSet write = impl_->descriptorWrite;
            write.dstSet = impl_->descriptorSet;
            table.UpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }

        VkPushConstantRange pushRange{};
        pushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
        pushRange.offset = 0;
        pushRange.size = 8;
        VkPipelineLayoutCreateInfo layoutInfo{};
        layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &impl_->setLayout;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &pushRange;
        if (!succeed(table.CreatePipelineLayout(device, &layoutInfo, nullptr, &impl_->layout), "vkCreatePipelineLayout")) {
            return fail(unavailableReason());
        }

        VkPipelineShaderStageCreateInfo stages[2] = {};
        stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = impl_->vertexModule;
        stages[0].pName = "main";
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = impl_->fragmentModule;
        stages[1].pName = "main";

        // The seam's vertex layout (mol/render/scene.h), spelled once. The GL
        // renderer declares the same five attributes through VertexAttribPointer.
        VkVertexInputBindingDescription vertexBinding{};
        vertexBinding.binding = 0;
        vertexBinding.stride = static_cast<u32>(sizeof(cx::render::Vertex));
        vertexBinding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        VkVertexInputAttributeDescription attributes[5] = {};
        attributes[0] = VkVertexInputAttributeDescription{0, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<u32>(offsetof(cx::render::Vertex, x))};
        attributes[1] = VkVertexInputAttributeDescription{1, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<u32>(offsetof(cx::render::Vertex, u))};
        attributes[2] = VkVertexInputAttributeDescription{2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<u32>(offsetof(cx::render::Vertex, r))};
        attributes[3] = VkVertexInputAttributeDescription{3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<u32>(offsetof(cx::render::Vertex, rectX))};
        attributes[4] = VkVertexInputAttributeDescription{4, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<u32>(offsetof(cx::render::Vertex, radius))};

        VkPipelineVertexInputStateCreateInfo vertexInput{};

        vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vertexInput.vertexBindingDescriptionCount = 1;
        vertexInput.pVertexBindingDescriptions = &vertexBinding;
        vertexInput.vertexAttributeDescriptionCount = 5;
        vertexInput.pVertexAttributeDescriptions = attributes;

        VkPipelineInputAssemblyStateCreateInfo assembly{};

        assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo viewportState{};

        viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo raster{};

        raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
        raster.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo multisample{};

        multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        // GL's BlendFunc(SrcAlpha, OneMinusSrcAlpha) applies to colour and alpha
        // alike, so the Vulkan blend state uses the same factors for both.
        VkPipelineColorBlendAttachmentState blendAttachment{};
        blendAttachment.blendEnable = VK_TRUE;
        blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
        blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
        blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo blend{};
        blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        blend.attachmentCount = 1;
        blend.pAttachments = &blendAttachment;

        // Viewport and scissor are per-frame (damage rects) and per-density, so
        // they are dynamic state like the GL path's Viewport/Scissor calls.
        const VkDynamicState dynamicStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{};
        dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = dynamicStates;

        VkGraphicsPipelineCreateInfo pipelineInfo{};

        pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInput;
        pipelineInfo.pInputAssemblyState = &assembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &raster;
        pipelineInfo.pMultisampleState = &multisample;
        pipelineInfo.pColorBlendState = &blend;
        pipelineInfo.pDynamicState = &dynamic;
        pipelineInfo.layout = impl_->layout;
        // A render pass pipeline against a render pass; on the modern path the
        // same pipeline declares the attachment format instead, and the
        // renderPass member stays null.
        VkPipelineRenderingCreateInfo rendering{};
        rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        // The format has to outlive the create call: pColorAttachmentFormats is
        // read by the driver, not copied by this scope.
        const VkFormat colorFormat = target.colorFormat();
        if (impl_->path == route::Path::Dynamic) {
            rendering.colorAttachmentCount = 1;
            rendering.pColorAttachmentFormats = &colorFormat;
            pipelineInfo.pNext = &rendering;
        } else {
            pipelineInfo.renderPass = target.renderPass();
        }
        pipelineInfo.subpass = 0;
        if (!succeed(table.CreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &impl_->pipeline), "vkCreateGraphicsPipelines")) {
            return fail(unavailableReason());
        }

        rendererReason[0] = '\0';
        resize(target.width(), target.height());

        return true;
    }

    bool VkRenderer::valid() const noexcept {
        return impl_ != nullptr && impl_->pipeline != VK_NULL_HANDLE && impl_->target != nullptr;
    }

    void VkRenderer::resize(i32 width, i32 height) noexcept {
        impl_->width = width > 0 ? width : 0;
        impl_->height = height > 0 ? height : 0;
    }

    void VkRenderer::setContentScale(f32 scale) noexcept {
        impl_->scene.setContentScale(scale);
    }

    f32 VkRenderer::contentScale() const noexcept {
        return impl_->scene.contentScale();
    }

    void VkRenderer::setTextBackend(cx::TextBackend* backend) noexcept {
        impl_->scene.setTextBackend(backend);
    }

    cx::TextBackend* VkRenderer::textBackend() const noexcept {
        return impl_->scene.textBackend();
    }

    void VkRenderer::draw(cx::DrawList const& list, cx::Rect const* damage, u32 damageCount) noexcept {
        if (!valid()) {
            return;
        }
        OffscreenTarget& target = *impl_->target;
        Device* shared = cx::vk::device();
        if (shared == nullptr) {
            return;
        }
        Api& table = api();

        impl_->uploads.clear();
        if (impl_->stagingBytes.length() > 0u) {
            impl_->stagingBytes.reset();
        }
        impl_->scene.build(list);

        const stl::Vector<cx::render::Vertex>& vertices = impl_->scene.vertices();
        const stl::Vector<u32>& indices = impl_->scene.indices();
        const stl::Vector<cx::render::Group>& groups = impl_->scene.groups();

        const f32 contentScale = impl_->scene.contentScale();
        const auto toPixels = [contentScale](f32 value) noexcept {
            return static_cast<i32>(value * contentScale);
        };
        const i32 pixelWidth = toPixels(static_cast<f32>(impl_->width));
        const i32 pixelHeight = toPixels(static_cast<f32>(impl_->height));

        const VkCommandBuffer commands = target.beginFrame();
        if (commands == VK_NULL_HANDLE) {
            return;
        }

        impl_->calls = 0;

        // Glyph masks first: they are texture copies, and the render pass reads the
        // atlas through a descriptor, so the copies have to land before it starts.
        if (impl_->uploads.length() > 0u) {
            if (!impl_->staging.ensure(*shared, static_cast<VkDeviceSize>(impl_->stagingBytes.length()), VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) {
                // Close the frame: an open command buffer would make every later
                // draw() a no-op.
                target.endPass();

                return;
            }
            std::memcpy(impl_->staging.mapped, impl_->stagingBytes.data(), impl_->stagingBytes.length());

            VkBufferMemoryBarrier hostBarrier{};

            hostBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            hostBarrier.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
            hostBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            hostBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            hostBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            hostBarrier.buffer = impl_->staging.buffer;
            hostBarrier.offset = 0;
            hostBarrier.size = VK_WHOLE_SIZE;

            VkImageMemoryBarrier toDestination{};

            toDestination.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            toDestination.oldLayout = impl_->atlasLayout;
            toDestination.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            toDestination.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toDestination.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toDestination.image = impl_->atlas;
            toDestination.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            toDestination.subresourceRange.levelCount = 1;
            toDestination.subresourceRange.layerCount = 1;
            toDestination.srcAccessMask = impl_->atlasLayout == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_SHADER_READ_BIT;
            toDestination.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            table.CmdPipelineBarrier(
                commands,
                impl_->atlasLayout == VK_IMAGE_LAYOUT_UNDEFINED ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                0,
                0,
                nullptr,
                1,
                &hostBarrier,
                1,
                &toDestination
            );
            impl_->atlasLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

            for (size_t i = 0; i < impl_->uploads.length(); ++i) {
                const PendingUpload& upload = impl_->uploads[i];
                VkBufferImageCopy region{};
                region.bufferOffset = upload.offset;
                region.bufferRowLength = 0;
                region.bufferImageHeight = 0;
                region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                region.imageSubresource.mipLevel = 0;
                region.imageSubresource.baseArrayLayer = 0;
                region.imageSubresource.layerCount = 1;
                region.imageOffset = VkOffset3D{static_cast<i32>(upload.x), static_cast<i32>(upload.y), 0};
                region.imageExtent = VkExtent3D{static_cast<u32>(upload.width), static_cast<u32>(upload.height), 1};
                table.CmdCopyBufferToImage(commands, impl_->staging.buffer, impl_->atlas, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            }

            VkImageMemoryBarrier toShader{};

            toShader.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            toShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            toShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            toShader.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toShader.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toShader.image = impl_->atlas;
            toShader.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            toShader.subresourceRange.levelCount = 1;
            toShader.subresourceRange.layerCount = 1;
            toShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            toShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            table.CmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toShader);
            impl_->atlasLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        } else if (impl_->atlasLayout == VK_IMAGE_LAYOUT_UNDEFINED) {
            // A frame with no text still samples nothing, but the layout has to be
            // legal before the descriptor is dereferenced.
            VkImageMemoryBarrier toShader{};
            toShader.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            toShader.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            toShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            toShader.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toShader.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toShader.image = impl_->atlas;
            toShader.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            toShader.subresourceRange.levelCount = 1;
            toShader.subresourceRange.layerCount = 1;
            toShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            table.CmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toShader);
            impl_->atlasLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }

        target.beginPass();

        VkViewport viewport{};
        viewport.x = 0.0f;
        viewport.y = 0.0f;
        viewport.width = static_cast<f32>(pixelWidth);
        viewport.height = static_cast<f32>(pixelHeight);
        viewport.minDepth = 0.0f;
        viewport.maxDepth = 1.0f;
        table.CmdSetViewport(commands, 0, 1, &viewport);

        // The draw list is in logical points: the shader maps them with the logical
        // size while the viewport/scissor cover the physical extent, exactly like
        // the GL path's uniform + physical viewport.
        struct Push {
            f32 width;
            f32 height;
        } push{static_cast<f32>(impl_->width), static_cast<f32>(impl_->height)};
        table.CmdPushConstants(commands, impl_->layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(Push), &push);

        if (vertices.length() > 0u) {
            if (!impl_->vertices.ensure(*shared, static_cast<VkDeviceSize>(vertices.length() * sizeof(cx::render::Vertex)), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) {
                target.endPass();
                return;
            }
            if (!impl_->indices.ensure(*shared, static_cast<VkDeviceSize>(indices.length() * sizeof(u32)), VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) {
                target.endPass();
                return;
            }
            std::memcpy(impl_->vertices.mapped, vertices.data(), vertices.length() * sizeof(cx::render::Vertex));
            std::memcpy(impl_->indices.mapped, indices.data(), indices.length() * sizeof(u32));

            // Host writes to a coherent buffer, then queue submit: the submit is the
            // host/device synchronisation point for this pattern (no barrier).
            table.CmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, impl_->pipeline);
            if (impl_->pushDescriptors) {
                // One immutable write per frame: the atlas never changes its
                // sampler, view or layout, so the push carries the same bytes a
                // bound set would.
                table.pushDescriptorSet(commands, impl_->layout, 0, 1, &impl_->descriptorWrite);
            } else {
                table.CmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, impl_->layout, 0, 1, &impl_->descriptorSet, 0, nullptr);
            }
            const VkDeviceSize vertexOffset = 0;
            table.CmdBindVertexBuffers(commands, 0, 1, &impl_->vertices.buffer, &vertexOffset);
            table.CmdBindIndexBuffer(commands, impl_->indices.buffer, 0, VK_INDEX_TYPE_UINT32);

            auto drawGroup = [&](cx::render::Group const& group, cx::Rect scissor) noexcept {
                const f32 x0 = scissor.x < 0.0f ? 0.0f : scissor.x;
                const f32 y0 = scissor.y < 0.0f ? 0.0f : scissor.y;
                const f32 x1 = scissor.right() > static_cast<f32>(impl_->width) ? static_cast<f32>(impl_->width) : scissor.right();
                const f32 y1 = scissor.bottom() > static_cast<f32>(impl_->height) ? static_cast<f32>(impl_->height) : scissor.bottom();
                if (!(x1 > x0) || !(y1 > y0)) {
                    return;
                }
                const i32 px0 = toPixels(x0);
                const i32 px1 = toPixels(x1);
                // Vulkan's framebuffer origin is the top-left corner, so unlike GL
                // there is no y flip: the logical y is the scissor offset.
                const i32 py0 = toPixels(y0);
                const i32 py1 = toPixels(y1);
                const i32 sw = px1 - px0;
                const i32 sh = py1 - py0;
                if (sw <= 0 || sh <= 0) {
                    return;
                }
                VkRect2D rect{};
                rect.offset = VkOffset2D{px0, py0};
                rect.extent = VkExtent2D{static_cast<u32>(sw), static_cast<u32>(sh)};
                table.CmdSetScissor(commands, 0, 1, &rect);
                table.CmdDrawIndexed(commands, group.indexCount, 1, group.firstIndex, 0, 0);
                impl_->calls++;
            };

            const cx::Rect full{0.0f, 0.0f, static_cast<f32>(impl_->width), static_cast<f32>(impl_->height)};
            if (damage == nullptr || damageCount == 0u) {
                for (size_t i = 0; i < groups.length(); ++i) {
                    const cx::render::Group& group = groups[i];
                    drawGroup(group, group.clipped ? cx::intersect(group.clip, full) : full);
                }
            } else {
                for (u32 d = 0; d < damageCount; ++d) {
                    for (size_t i = 0; i < groups.length(); ++i) {
                        const cx::render::Group& group = groups[i];
                        const cx::Rect scissor = group.clipped ? cx::intersect(group.clip, damage[d]) : damage[d];
                        drawGroup(group, scissor);
                    }
                }
            }
        }

        target.endPass();
    }

    i32 VkRenderer::width() const noexcept {
        return impl_->width;
    }

    i32 VkRenderer::height() const noexcept {
        return impl_->height;
    }

    u32 VkRenderer::drawCalls() const noexcept {
        return impl_->calls;
    }

    u32 VkRenderer::vertexCount() const noexcept {
        return static_cast<u32>(impl_->scene.vertices().length());
    }

    u32 VkRenderer::vertexCapacity() const noexcept {
        return static_cast<u32>(impl_->scene.vertices().capacity());
    }

    u32 VkRenderer::atlasGlyphs() const noexcept {
        return impl_->scene.atlasGlyphs();
    }

    u32 VkRenderer::atlasSize() const noexcept {
        return impl_->scene.atlasSize();
    }

    i32 VkRenderer::atlasGlyphWidth(u32 codepoint) const noexcept {
        return impl_->scene.atlasGlyphWidth(codepoint);
    }

    i32 VkRenderer::atlasGlyphHeight(u32 codepoint) const noexcept {
        return impl_->scene.atlasGlyphHeight(codepoint);
    }

    i32 VkRenderer::atlasShapedGlyphWidth(u32 glyphId) const noexcept {
        return impl_->scene.atlasShapedGlyphWidth(glyphId);
    }

    i32 VkRenderer::atlasShapedGlyphHeight(u32 glyphId) const noexcept {
        return impl_->scene.atlasShapedGlyphHeight(glyphId);
    }

    char const* VkRenderer::backendName() const noexcept {
        return "vk";
    }

    route::Path VkRenderer::path() const noexcept {
        return impl_->path;
    }

    char const* VkRenderer::deviceName() const noexcept {
        Device* shared = cx::vk::device();

        return shared != nullptr ? shared->name : "";
    }

    char const* VkRenderer::reason() const noexcept {
        return rendererReason;
    }
}
#endif
