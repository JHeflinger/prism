#include "vupdate.h"
#include <easylogger.h>
#include <util/logger.h>
#include "ui/panels/recording.h"
#include "renderer/vulkan/vresource.h"
#include "renderer/vulkan/vutils.h"
#include "renderer/vulkan/vinit.h"
#include "renderer/vulkan/vclean.h"
#include "renderer/subsurface.h"
#include "renderer/renderer.h"
#include "renderer/texture.h"
#include "renderer/overlay.h"
#include "renderer/rmath.h"
#include "renderer/rig.h"

#define TRANSFER_ACQUIRE_VERTICES   (1 << 0)
#define TRANSFER_ACQUIRE_NORMALS    (1 << 1)
#define TRANSFER_ACQUIRE_TRIANGLES  (1 << 2)
#define TRANSFER_ACQUIRE_SPLATS     (1 << 3)
#define TRANSFER_ACQUIRE_EMISSIVES  (1 << 4)
#define TRANSFER_ACQUIRE_ALIASES    (1 << 5)
#define TRANSFER_ACQUIRE_MATERIALS  (1 << 6)
#define TRANSFER_ACQUIRE_LIGHTS     (1 << 7)
#define TRANSFER_ACQUIRE_TRANSFORMS (1 << 8)
#define TRANSFER_ACQUIRE_POSES      (1 << 9)
#define TRANSFER_ACQUIRE_SKINS      (1 << 10)
#define TRANSFER_ACQUIRE_UVS        (1 << 11)
#define PENDING(x) RawRendererRef()->vulkan.core.transfer.pending |= x

// TODO:we should be able to delete these 3 functions later after rendergraph is done!!
static BOOL DenoiseActive() {
    RendererConfig* cfg = &(RendererCamera()->config);
    return cfg->denoise &&
        (cfg->flags & PATHTRACE_SHADER_FLAG) &&
        (cfg->flags & DENOISE_SHADER_FLAG) &&
        cfg->debug == DEBUG_NONE;
}

static BOOL PathTraceDebug(DebugConfig debug) {
    return debug == DEBUG_BOUNCES || debug == DEBUG_SSS_PATH || debug == DEBUG_SSS_COST || debug == DEBUG_VARIANCE || debug == DEBUG_TRANSPORT_VARIANCE;
}

static uint32_t DenoisePasses() {
    size_t iterations = RendererCamera()->config.denoiseiterations;
    if (iterations > 10) iterations = 10;
    return 2u + (uint32_t)iterations;
}

static void UploadSceneList(const void* data, size_t stride, size_t size, size_t maxsize, VkBuffer buffer, uint32_t pending) {
    if (stride * maxsize == 0) return;
    if (!VUTIL_AsyncCopyHostToBuffer((void*)data, stride * size, stride * maxsize, buffer)) return;
    PENDING(pending);
}

void VUPDT_Subsurface(VulkanDataBuffer* gsss) {
    static uint32_t empty[4] = { 0, 0, 0, 0 };
    const size_t gssssize = RawRendererRef()->geometry.gsss.size;
    vkDeviceWaitIdle(RawRendererRef()->vulkan.core.general.interface);
    BOOL has = gssssize >= 4;
    size_t bytes = has ? gssssize * sizeof(uint32_t) : sizeof(empty);
    VUTIL_DestroyBuffer(*gsss);
    VUTIL_CreateBuffer(
        bytes,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        gsss);
    VUTIL_CopyHostToBuffer(has ? RawRendererRef()->geometry.gsss.data : (void*)empty, bytes, bytes, gsss->buffer);
    ResolveSubsurfaceUpdate();
}

void VUPDT_Textures(VulkanDataBuffer* textures) {
    vkDeviceWaitIdle(RawRendererRef()->vulkan.core.general.interface);
    ARRLIST_uint32_t* packed = &(RawRendererRef()->geometry.textures);
    if (TexturesNeedUpdate() || packed->size == 0 || packed->data == NULL) PackTextures();
    ResolveTextureUpdate();
    size_t bytes = packed->size * sizeof(uint32_t);
    VkPhysicalDeviceProperties props = { 0 };
    vkGetPhysicalDeviceProperties(RawRendererRef()->vulkan.core.general.gpu, &props);
    if (bytes > props.limits.maxStorageBufferRange) {
        logerror("Textures need %zu MB of GPU memory, but this GPU can bind at most %u MB in one buffer - textures are disabled until some are removed or downsized",
            bytes >> 20, props.limits.maxStorageBufferRange >> 20);
        ARRLIST_uint32_t_clear(packed);
        ARRLIST_uint32_t_zero(packed, 1);
        bytes = sizeof(uint32_t);
    }
    VUTIL_DestroyBuffer(*textures);
    VUTIL_CreateBuffer(
        bytes,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        textures);
    VUTIL_CopyHostToBuffer(packed->data, bytes, bytes, textures->buffer);
    size_t words = bytes / sizeof(uint32_t);
    ARRLIST_uint32_t_clear(packed);
    packed->size = words;
}

void VUPDT_Simulation(VulkanFluidSimulation* vfs) {
    float temp[8] = { 0 };
    size_t ss = SimSize(RawRendererRef()->geometry.fluid);
    VUTIL_UploadImage3D(
        &(vfs->density.image),
        ss > 8 ? RawRendererRef()->geometry.fluid.density : temp,
        RawRendererRef()->geometry.fluid.width + 2,
        RawRendererRef()->geometry.fluid.height + 2,
        RawRendererRef()->geometry.fluid.length + 2,
        VK_FORMAT_R32_SFLOAT);
}

void VUPDT_Transforms(VulkanDataBuffer* transforms) {
    UploadSceneList(RawRendererRef()->geometry.meshes.data, sizeof(MeshDescriptor), RawRendererRef()->geometry.meshes.size,
        RawRendererRef()->geometry.meshes.maxsize, transforms->buffer, TRANSFER_ACQUIRE_TRANSFORMS);
}

void VUPDT_Skins(VulkanDataBuffer* skins) {
    UploadSceneList(RawRendererRef()->geometry.skins.data, sizeof(VertexSkin), RawRendererRef()->geometry.skins.size,
        RawRendererRef()->geometry.skins.maxsize, skins->buffer, TRANSFER_ACQUIRE_SKINS);
}

void VUPDT_Poses(VulkanDataBuffer* poses) {
    UploadSceneList(RawRendererRef()->geometry.poses.data, sizeof(mat4), RawRendererRef()->geometry.poses.size,
        RawRendererRef()->geometry.poses.maxsize, poses->buffer, TRANSFER_ACQUIRE_POSES);
}

void VUPDT_Lights(VulkanDataBuffer* lights) {
    UploadSceneList(RawRendererRef()->geometry.lights.data, sizeof(SceneLight), RawRendererRef()->geometry.lights.size,
        RawRendererRef()->geometry.lights.maxsize, lights->buffer, TRANSFER_ACQUIRE_LIGHTS);
}

void VUPDT_Normals(VulkanTransformables* normals) {
    UploadSceneList(RawRendererRef()->geometry.normals.data, sizeof(vec4), RawRendererRef()->geometry.normals.size,
        RawRendererRef()->geometry.normals.maxsize, normals->original.buffer, TRANSFER_ACQUIRE_NORMALS);
}

void VUPDT_UVs(VulkanDataBuffer* uvs) {
    UploadSceneList(RawRendererRef()->geometry.uvs.data, sizeof(vec2), RawRendererRef()->geometry.uvs.size,
        RawRendererRef()->geometry.uvs.maxsize, uvs->buffer, TRANSFER_ACQUIRE_UVS);
}

void VUPDT_Vertices(VulkanTransformables* vertices) {
    UploadSceneList(RawRendererRef()->geometry.vertices.data, sizeof(vec4), RawRendererRef()->geometry.vertices.size,
        RawRendererRef()->geometry.vertices.maxsize, vertices->original.buffer, TRANSFER_ACQUIRE_VERTICES);
}

void VUPDT_Triangles(VulkanDataBuffer* triangles) {
    UploadSceneList(RawRendererRef()->geometry.triangles.data, sizeof(Triangle), RawRendererRef()->geometry.triangles.size,
        RawRendererRef()->geometry.triangles.maxsize, triangles->buffer, TRANSFER_ACQUIRE_TRIANGLES);
}

void VUPDT_Splats(VulkanSplats* splats) {
    UploadSceneList(RawRendererRef()->geometry.splats.data, sizeof(GaussianSplat), RawRendererRef()->geometry.splats.size,
        RawRendererRef()->geometry.splats.maxsize, splats->original.buffer, TRANSFER_ACQUIRE_SPLATS);
}

void VUPDT_Emissives(VulkanDataBuffer* emissives) {
    UploadSceneList(RawRendererRef()->geometry.emissives.data, sizeof(TriangleID), RawRendererRef()->geometry.emissives.size,
        RawRendererRef()->geometry.emissives.maxsize, emissives->buffer, TRANSFER_ACQUIRE_EMISSIVES);
}

void VUPDT_Aliases(VulkanDataBuffer* aliases) {
    UploadSceneList(RawRendererRef()->geometry.aliases.data, sizeof(EmissionAlias), RawRendererRef()->geometry.aliases.size,
        RawRendererRef()->geometry.aliases.maxsize, aliases->buffer, TRANSFER_ACQUIRE_ALIASES);
}

void VUPDT_Materials(VulkanDataBuffer* materials) {
    UploadSceneList(RawRendererRef()->geometry.materials.data, sizeof(SurfaceMaterial), RawRendererRef()->geometry.materials.size,
        RawRendererRef()->geometry.materials.maxsize, materials->buffer, TRANSFER_ACQUIRE_MATERIALS);
}

void VUPDT_RecordCommand(VkCommandBuffer command) {
    VkCommandBufferBeginInfo beginInfo = { 0 };
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    VkResult result = vkBeginCommandBuffer(command, &beginInfo);
    EZ_ASSERT(result == VK_SUCCESS, "Failed to begin recording command buffer!");

    // ownership aquisition
    VulkanFamilyGroup families = VUTIL_FindQueueFamilies(RawRendererRef()->vulkan.core.general.gpu);
    if (RawRendererRef()->vulkan.core.transfer.pending) {
        if (families.transfer.value != families.graphics.value) {
            VkBufferMemoryBarrier barriers[12] = { 0 };
            uint32_t count = 0;
            #define MAYBE_ACQUIRE(flag, buf) \
                if (RawRendererRef()->vulkan.core.transfer.pending & (flag)) { \
                    barriers[count++] = (VkBufferMemoryBarrier){ \
                        .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, \
                        .srcAccessMask       = 0, \
                        .dstAccessMask       = VK_ACCESS_SHADER_READ_BIT, \
                        .srcQueueFamilyIndex = families.transfer.value, \
                        .dstQueueFamilyIndex = families.graphics.value, \
                        .buffer              = (buf), \
                        .size                = VK_WHOLE_SIZE \
                    }; \
                }
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_VERTICES, RawRendererRef()->vulkan.core.geometry.vertices.original.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_MATERIALS, RawRendererRef()->vulkan.core.geometry.materials.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_LIGHTS, RawRendererRef()->vulkan.core.geometry.lights.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_EMISSIVES, RawRendererRef()->vulkan.core.geometry.emissives.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_ALIASES, RawRendererRef()->vulkan.core.geometry.aliases.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_TRIANGLES, RawRendererRef()->vulkan.core.geometry.triangles.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_SPLATS, RawRendererRef()->vulkan.core.geometry.splats.original.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_NORMALS, RawRendererRef()->vulkan.core.geometry.normals.original.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_TRANSFORMS, RawRendererRef()->vulkan.core.geometry.transforms.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_POSES, RawRendererRef()->vulkan.core.geometry.poses.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_SKINS, RawRendererRef()->vulkan.core.geometry.skins.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_UVS, RawRendererRef()->vulkan.core.geometry.uvs.buffer)
            #undef MAYBE_ACQUIRE
            if (count > 0) vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, count, barriers, 0, NULL);
        }
        RawRendererRef()->vulkan.core.transfer.pending = 0;
    }

    // bvh configuration
    BOOL queue_update_splats_bvh = FALSE;
    if (RawRendererRef()->geometry.changes.update_bvh) {
        RawRendererRef()->geometry.changes.update_bvh--;
        RendererCamera()->config.flags |= BVH_PIPELINE_FLAGS;
        queue_update_splats_bvh = TRUE;
    } else {
        RendererCamera()->config.flags &= ~(BVH_PIPELINE_FLAGS);
    }

    // execute shader stages
    uint32_t radix_bits = 0;
    #define _record_push_constants(elements) { \
        VulkanPushConstants pc = { elements, radix_bits, !queue_update_splats_bvh, 0 }; \
        vkCmdPushConstants( \
            command, \
            RawRendererRef()->vulkan.core.context.pipeline.layout[i], \
            VK_SHADER_STAGE_COMPUTE_BIT, \
            0, sizeof(VulkanPushConstants), &pc);}
    PipelineFlags pflags = RendererCamera()->config.flags;
    if (PathTraceDebug(RendererCamera()->config.debug)) {
        pflags |= (PATHTRACE_SHADER_FLAG | TONEMAP_SHADER_FLAG);
        pflags &= ~OVERLAY_SHADER_FLAG;
    }
    for (size_t i = 0; i < RawRendererRef()->vulkan.core.shaders.size; i++) {
        if (!(pflags & (1u << i))) continue;

        if (((1u << i) & DENOISE_SHADER_FLAG)) {
            if (!DenoiseActive()) continue;
            uint32_t passes = DenoisePasses();
            uint32_t pixels = (uint32_t)RawRendererRef()->dimensions.x * (uint32_t)RawRendererRef()->dimensions.y;
            vkCmdBindPipeline(
                command,
                VK_PIPELINE_BIND_POINT_COMPUTE,
                RawRendererRef()->vulkan.core.context.pipeline.pipeline[i]);
            vkCmdBindDescriptorSets(
                command,
                VK_PIPELINE_BIND_POINT_COMPUTE,
                RawRendererRef()->vulkan.core.context.pipeline.layout[i],
                0,
                1,
                &(RawRendererRef()->vulkan.core.context.renderdata.descriptors[i].sets[RawRendererRef()->swapchain.index]),
                0,
                NULL);
            for (uint32_t pass = 0; pass < passes; pass++) {
                VulkanPushConstants pc = { pass, passes, 0, 0 };
                vkCmdPushConstants(
                    command,
                    RawRendererRef()->vulkan.core.context.pipeline.layout[i],
                    VK_SHADER_STAGE_COMPUTE_BIT,
                    0, sizeof(VulkanPushConstants), &pc);
                vkCmdDispatch(command, ceil(pixels / ((float)INVOCATION_GROUP_SIZE)), 1, 1);
                VUTIL_RecordGeneralBarrier(command);
            }
            continue;
        }

        uint32_t invocations = (uint32_t)RawRendererRef()->dimensions.x * (uint32_t)RawRendererRef()->dimensions.y;
        uint32_t bvh_elements_size = !queue_update_splats_bvh ? RawRendererRef()->geometry.splats.size : RawRendererRef()->geometry.triangles.size;

        if ((1u << i) & VERTEX_SHADER_FLAG) {
            uint32_t nverts = (uint32_t)RawRendererRef()->geometry.vertices.size;
            BOOL triangle_pass = RawRendererRef()->geometry.normals.size > 0 || queue_update_splats_bvh;
            uint32_t ntris = triangle_pass ? (uint32_t)RawRendererRef()->geometry.triangles.size : 0;
            uint32_t nsplats = queue_update_splats_bvh ? (uint32_t)RawRendererRef()->geometry.splats.size : 0;
            invocations = ntris > nverts ? (ntris > nsplats ? ntris : nsplats) : (nverts > nsplats ? nverts : nsplats);
            VulkanPushConstants pc = { (uint32_t)RawRendererRef()->geometry.meshes.size, nverts, nsplats, ntris };
            vkCmdPushConstants(
                command,
                RawRendererRef()->vulkan.core.context.pipeline.layout[i],
                VK_SHADER_STAGE_COMPUTE_BIT,
                0, sizeof(VulkanPushConstants), &pc);
        }

        if (((1u << i) & CENTROID_SHADER_FLAG) ||
            ((1u << i) & HISTOGRAM_SHADER_FLAG) ||
            ((1u << i) & SCATTER_SHADER_FLAG) ||
            ((1u << i) & LEAVES_SHADER_FLAG) ||
            ((1u << i) & BVH_SHADER_FLAG) ||
            ((1u << i) & REBIND_SHADER_FLAG)){
            invocations = bvh_elements_size;
            _record_push_constants(bvh_elements_size);
        }

        if ((1u << i) & HISTORY_SHADER_FLAG) {
            uint32_t wg = ceil(bvh_elements_size / ((float)INVOCATION_GROUP_SIZE));
            invocations = wg*16;
            _record_push_constants(wg);
        }

        vkCmdBindPipeline(
            command,
            VK_PIPELINE_BIND_POINT_COMPUTE,
            RawRendererRef()->vulkan.core.context.pipeline.pipeline[i]);
        vkCmdBindDescriptorSets(
            command,
            VK_PIPELINE_BIND_POINT_COMPUTE,
            RawRendererRef()->vulkan.core.context.pipeline.layout[i],
            0,
            1,
            &(RawRendererRef()->vulkan.core.context.renderdata.descriptors[i].sets[RawRendererRef()->swapchain.index]),
            0,
            NULL);
        vkCmdDispatch(command, ceil((invocations) / ((float)INVOCATION_GROUP_SIZE)), 1, 1);
        VUTIL_RecordGeneralBarrier(command);

        if ((1u << i) & SCATTER_SHADER_FLAG) {
            radix_bits += 4;
            if (radix_bits < 32) i -= 3;
        }

        if (queue_update_splats_bvh && (1u << i) & REBIND_SHADER_FLAG) {
            queue_update_splats_bvh = FALSE;
            radix_bits = 0;
            i -= 7;
        }
    }

    // Copy image to staging
    {
        VkImageMemoryBarrier imgBarrier = {0};
        imgBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        imgBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        imgBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        imgBarrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        imgBarrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        imgBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        imgBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        imgBarrier.image = RawRendererRef()->vulkan.core.context.targets[RawRendererRef()->swapchain.index].image;
        imgBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        imgBarrier.subresourceRange.baseMipLevel = 0;
        imgBarrier.subresourceRange.levelCount = 1;
        imgBarrier.subresourceRange.baseArrayLayer = 0;
        imgBarrier.subresourceRange.layerCount = 1;
        vkCmdPipelineBarrier(
            command,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, NULL, 0, NULL, 1, &imgBarrier);
        VkBufferImageCopy region = { 0 };
        region.bufferOffset = 0;
        region.bufferRowLength = 0;
        region.bufferImageHeight = 0;
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel = 0;
        region.imageSubresource.baseArrayLayer = 0;
        region.imageSubresource.layerCount = 1;
        region.imageOffset = (VkOffset3D){ 0, 0, 0 };
        region.imageExtent = (VkExtent3D){ RawRendererRef()->dimensions.x, RawRendererRef()->dimensions.y, 1 };
        vkCmdCopyImageToBuffer(
            command,
            RawRendererRef()->vulkan.core.context.targets[RawRendererRef()->swapchain.index].image,
            VK_IMAGE_LAYOUT_GENERAL, RawRendererRef()->vulkan.core.bridge[RawRendererRef()->swapchain.index].buffer, 1, &region);
    }

    // Copy overlay ssbo back over
    {
        VkBufferMemoryBarrier bufferBarrier = {0};
        bufferBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        bufferBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        bufferBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        bufferBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bufferBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bufferBarrier.buffer = RawRendererRef()->vulkan.core.context.renderdata.overlay_ssbos[RawRendererRef()->swapchain.index].buffer;
        bufferBarrier.offset = 0;
        bufferBarrier.size = sizeof(OverlaySSBO);
        vkCmdPipelineBarrier(
            command,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, NULL, 1, &bufferBarrier, 0, NULL);
        VkBufferCopy copyRegion = {0};
        copyRegion.srcOffset = 0;
        copyRegion.dstOffset = 0;
        copyRegion.size = sizeof(OverlaySSBO);
        vkCmdCopyBuffer(
            command,
            RawRendererRef()->vulkan.core.context.renderdata.overlay_ssbos[RawRendererRef()->swapchain.index].buffer,
            RawRendererRef()->vulkan.core.context.renderdata.overlay_bridge[RawRendererRef()->swapchain.index].buffer, 1, &copyRegion);
    }

    // End command
    result = vkEndCommandBuffer(command);
    if (result != VK_SUCCESS) {
        EZ_FATAL("Failed to record command!");
    }
    #undef _record_push_constants
}

void VUPDT_DescriptorSets(VulkanDescriptors* descriptors) {
    size_t num_shaders = RawRendererRef()->vulkan.core.shaders.size;
    size_t safe = (RawRendererRef()->swapchain.index + 1) % CPUSWAP_LENGTH;
    for (size_t i = 0; i < num_shaders; i++) {
        VulkanShader* shader = RawRendererRef()->vulkan.core.shaders.data[i];
        size_t vars = shader->variables[0].size;
        VkDescriptorBufferInfo* bufferInfos = EZ_ALLOC(vars, sizeof(VkDescriptorBufferInfo));
        VkDescriptorImageInfo* imageInfos = EZ_ALLOC(vars, sizeof(VkDescriptorImageInfo));
        VkWriteDescriptorSet* descriptorWrites = EZ_ALLOC(vars, sizeof(VkWriteDescriptorSet));
        for (size_t k = 0; k < vars; k++) {
            VulkanBoundVariable var = shader->variables[safe].data[k];
            descriptorWrites[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            descriptorWrites[k].dstSet = descriptors[i].sets[safe];
            descriptorWrites[k].dstBinding = k;
            descriptorWrites[k].dstArrayElement = 0;
            descriptorWrites[k].descriptorType = (VkDescriptorType)var.type;
            descriptorWrites[k].descriptorCount = 1;
            if (var.type == STORAGE_IMAGE) {
                imageInfos[k].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
                imageInfos[k].imageView = var.data.reference ? *((VkImageView*)var.data.value) : (VkImageView)var.data.value;
                descriptorWrites[k].pImageInfo = &(imageInfos[k]);
            } else if (var.type == IMAGE_SAMPLER) {
                VulkanImageSampler* vis = (VulkanImageSampler*)(var.data.value);
                imageInfos[k].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                imageInfos[k].imageView = vis->image.view;
                imageInfos[k].sampler = vis->sampler;
                descriptorWrites[k].pImageInfo = &(imageInfos[k]);
            } else {
                bufferInfos[k].buffer = var.data.reference ? *((VkBuffer*)var.data.value) : (VkBuffer)var.data.value;
                bufferInfos[k].offset = 0;
                bufferInfos[k].range = var.size.size * ceil((var.size.count.reference ? 
                    (*((size_t*)var.size.count.value)) :
                    (size_t)var.size.count.value) / (var.size.reduction > 0.0f ? var.size.reduction : 1.0f));
                bufferInfos[k].range = bufferInfos[k].range > 0 ? bufferInfos[k].range : 1;
                descriptorWrites[k].pBufferInfo = &(bufferInfos[k]);
            }
        }
        vkUpdateDescriptorSets(RawRendererRef()->vulkan.core.general.interface, vars, descriptorWrites, 0, NULL);
        EZ_FREE(bufferInfos);
        EZ_FREE(imageInfos);
        EZ_FREE(descriptorWrites);
    }
}

void VUPDT_DescriptorSetsAll(VulkanDescriptors* descriptors) {
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        VUPDT_DescriptorSets(descriptors);
        RawRendererRef()->swapchain.index = (RawRendererRef()->swapchain.index + 1) % CPUSWAP_LENGTH;
    }
}
