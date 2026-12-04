#include "vupdate.h"
#include <easylogger.h>
#include <util/logger.h>
#include "renderer/vulkan/vutils.h"
#include "renderer/vulkan/vinit.h"
#include "renderer/vulkan/vclean.h"
#include "renderer/renderer.h"
#include "renderer/overlay.h"
#include "renderer/rmath.h"
#include "renderer/subsurface.h"
#include "renderer/rig.h"
#include "renderer/texture.h"
#include "ui/panels/recording.h"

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
#define PENDING(x) g_vupdt_renderer_ref->vulkan.core.transfer.pending |= x

static Renderer* g_vupdt_renderer_ref = NULL;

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

void VUPDT_ExternalBuffer(ShaderBuffer* ebuffer) {
    vkDeviceWaitIdle(g_vupdt_renderer_ref->vulkan.core.general.interface);
    if (ebuffer->vbuffersize != ebuffer->size) {
        VUTIL_DestroyBuffer(ebuffer->vbuffer);
        VUTIL_CreateBuffer(
            ebuffer->size > 0 ? ebuffer->size : 1,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
            &(ebuffer->vbuffer));
        ebuffer->vbuffersize = ebuffer->size;
    }
    if (ebuffer->size > 0) { 
        VUTIL_CopyHostToBuffer(
            ebuffer->data,
            ebuffer->size, ebuffer->size,
            ebuffer->vbuffer.buffer);
    }
}

void VUPDT_Subsurface(VulkanDataBuffer* gsss) {
    static uint32_t empty[4] = { 0, 0, 0, 0 };
    const size_t gssssize = g_vupdt_renderer_ref->geometry.gsss.size;
    vkDeviceWaitIdle(g_vupdt_renderer_ref->vulkan.core.general.interface);
    BOOL has = gssssize >= 4;
    size_t bytes = has ? gssssize * sizeof(uint32_t) : sizeof(empty);
    VUTIL_DestroyBuffer(*gsss);
    VUTIL_CreateBuffer(
        bytes,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        gsss);
    VUTIL_CopyHostToBuffer(has ? g_vupdt_renderer_ref->geometry.gsss.data : (void*)empty, bytes, bytes, gsss->buffer);
    ResolveSubsurfaceUpdate();
}

void VUPDT_Textures(VulkanDataBuffer* textures) {
    vkDeviceWaitIdle(g_vupdt_renderer_ref->vulkan.core.general.interface);
    ARRLIST_uint32_t* packed = &(g_vupdt_renderer_ref->geometry.textures);
    if (TexturesNeedUpdate() || packed->size == 0 || packed->data == NULL) PackTextures();
    ResolveTextureUpdate();
    size_t bytes = packed->size * sizeof(uint32_t);
    VkPhysicalDeviceProperties props = { 0 };
    vkGetPhysicalDeviceProperties(g_vupdt_renderer_ref->vulkan.core.general.gpu, &props);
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
    size_t ss = SimSize(g_vupdt_renderer_ref->geometry.fluid);
    VUTIL_UploadImage3D(
        &(vfs->density.image),
        ss > 8 ? g_vupdt_renderer_ref->geometry.fluid.density : temp,
        g_vupdt_renderer_ref->geometry.fluid.width + 2,
        g_vupdt_renderer_ref->geometry.fluid.height + 2,
        g_vupdt_renderer_ref->geometry.fluid.length + 2,
        VK_FORMAT_R32_SFLOAT);
}

void VUPDT_Transforms(VulkanDataBuffer* transforms) {
    if (sizeof(MeshDescriptor) * g_vupdt_renderer_ref->geometry.meshes.maxsize == 0) return;
    if (!VUTIL_AsyncCopyHostToBuffer(
        g_vupdt_renderer_ref->geometry.meshes.data,
        sizeof(MeshDescriptor) * g_vupdt_renderer_ref->geometry.meshes.size,
        sizeof(MeshDescriptor) * g_vupdt_renderer_ref->geometry.meshes.maxsize,
        transforms->buffer)) return;
    PENDING(TRANSFER_ACQUIRE_TRANSFORMS);
}

void VUPDT_Skins(VulkanDataBuffer* skins) {
    if (sizeof(VertexSkin) * g_vupdt_renderer_ref->geometry.skins.maxsize == 0) return;
    if (!VUTIL_AsyncCopyHostToBuffer(
        g_vupdt_renderer_ref->geometry.skins.data,
        sizeof(VertexSkin) * g_vupdt_renderer_ref->geometry.skins.size,
        sizeof(VertexSkin) * g_vupdt_renderer_ref->geometry.skins.maxsize,
        skins->buffer)) return;
    PENDING(TRANSFER_ACQUIRE_SKINS);
}

void VUPDT_Poses(VulkanDataBuffer* poses) {
    if (sizeof(mat4) * g_vupdt_renderer_ref->geometry.poses.maxsize == 0) return;
    if (!VUTIL_AsyncCopyHostToBuffer(
        g_vupdt_renderer_ref->geometry.poses.data,
        sizeof(mat4) * g_vupdt_renderer_ref->geometry.poses.size,
        sizeof(mat4) * g_vupdt_renderer_ref->geometry.poses.maxsize,
        poses->buffer)) return;
    PENDING(TRANSFER_ACQUIRE_POSES);
}

void VUPDT_Lights(VulkanDataBuffer* lights) {
    if (sizeof(SceneLight) * g_vupdt_renderer_ref->geometry.lights.maxsize == 0) return;
    if (!VUTIL_AsyncCopyHostToBuffer(
        g_vupdt_renderer_ref->geometry.lights.data,
        sizeof(SceneLight) * g_vupdt_renderer_ref->geometry.lights.size,
        sizeof(SceneLight) * g_vupdt_renderer_ref->geometry.lights.maxsize,
        lights->buffer)) return;
    PENDING(TRANSFER_ACQUIRE_LIGHTS);
}

void VUPDT_Normals(VulkanTransformables* normals) {
    if (sizeof(vec4) * g_vupdt_renderer_ref->geometry.normals.maxsize == 0) return;
    if (!VUTIL_AsyncCopyHostToBuffer(
        g_vupdt_renderer_ref->geometry.normals.data,
        sizeof(vec4) * g_vupdt_renderer_ref->geometry.normals.size,
        sizeof(vec4) * g_vupdt_renderer_ref->geometry.normals.maxsize,
        normals->original.buffer)) return;
    PENDING(TRANSFER_ACQUIRE_NORMALS);
}

void VUPDT_UVs(VulkanDataBuffer* uvs) {
    if (sizeof(vec2) * g_vupdt_renderer_ref->geometry.uvs.maxsize == 0) return;
    if (!VUTIL_AsyncCopyHostToBuffer(
        g_vupdt_renderer_ref->geometry.uvs.data,
        sizeof(vec2) * g_vupdt_renderer_ref->geometry.uvs.size,
        sizeof(vec2) * g_vupdt_renderer_ref->geometry.uvs.maxsize,
        uvs->buffer)) return;
    PENDING(TRANSFER_ACQUIRE_UVS);
}

void VUPDT_Vertices(VulkanTransformables* vertices) {
    if (sizeof(vec4) * g_vupdt_renderer_ref->geometry.vertices.maxsize == 0) return;
    if (!VUTIL_AsyncCopyHostToBuffer(
        g_vupdt_renderer_ref->geometry.vertices.data,
        sizeof(vec4) * g_vupdt_renderer_ref->geometry.vertices.size,
        sizeof(vec4) * g_vupdt_renderer_ref->geometry.vertices.maxsize,
        vertices->original.buffer)) return;
    PENDING(TRANSFER_ACQUIRE_VERTICES);
}

void VUPDT_Triangles(VulkanDataBuffer* triangles) {
    if (sizeof(Triangle) * g_vupdt_renderer_ref->geometry.triangles.maxsize == 0) return;
    if (!VUTIL_AsyncCopyHostToBuffer(
        g_vupdt_renderer_ref->geometry.triangles.data,
        sizeof(Triangle) * g_vupdt_renderer_ref->geometry.triangles.size,
        sizeof(Triangle) * g_vupdt_renderer_ref->geometry.triangles.maxsize,
        triangles->buffer)) return;
    PENDING(TRANSFER_ACQUIRE_TRIANGLES);
}

void VUPDT_Splats(VulkanSplats* splats) {
    if (sizeof(GaussianSplat) * g_vupdt_renderer_ref->geometry.splats.maxsize == 0) return;
    if (!VUTIL_AsyncCopyHostToBuffer(
        g_vupdt_renderer_ref->geometry.splats.data,
        sizeof(GaussianSplat) * g_vupdt_renderer_ref->geometry.splats.size,
        sizeof(GaussianSplat) * g_vupdt_renderer_ref->geometry.splats.maxsize,
        splats->original.buffer)) return;
    PENDING(TRANSFER_ACQUIRE_SPLATS);
}

void VUPDT_Emissives(VulkanDataBuffer* emissives) {
    if (sizeof(TriangleID) * g_vupdt_renderer_ref->geometry.emissives.maxsize == 0) return;
    if (!VUTIL_AsyncCopyHostToBuffer(
        g_vupdt_renderer_ref->geometry.emissives.data,
        sizeof(TriangleID) * g_vupdt_renderer_ref->geometry.emissives.size,
        sizeof(TriangleID) * g_vupdt_renderer_ref->geometry.emissives.maxsize,
        emissives->buffer)) return;
    PENDING(TRANSFER_ACQUIRE_EMISSIVES);
}

void VUPDT_Aliases(VulkanDataBuffer* aliases) {
    if (sizeof(EmissionAlias) * g_vupdt_renderer_ref->geometry.aliases.maxsize == 0) return;
    if (!VUTIL_AsyncCopyHostToBuffer(
        g_vupdt_renderer_ref->geometry.aliases.data,
        sizeof(EmissionAlias) * g_vupdt_renderer_ref->geometry.aliases.size,
        sizeof(EmissionAlias) * g_vupdt_renderer_ref->geometry.aliases.maxsize,
        aliases->buffer)) return;
    PENDING(TRANSFER_ACQUIRE_ALIASES);
}

void VUPDT_Materials(VulkanDataBuffer* materials) {
    if (sizeof(SurfaceMaterial) * g_vupdt_renderer_ref->geometry.materials.maxsize == 0) return;
    if (!VUTIL_AsyncCopyHostToBuffer(
        g_vupdt_renderer_ref->geometry.materials.data,
        sizeof(SurfaceMaterial) * g_vupdt_renderer_ref->geometry.materials.size,
        sizeof(SurfaceMaterial) * g_vupdt_renderer_ref->geometry.materials.maxsize,
        materials->buffer)) return;
    PENDING(TRANSFER_ACQUIRE_MATERIALS);
}

void VUPDT_RecordCommand(VkCommandBuffer command) {
    VkCommandBufferBeginInfo beginInfo = { 0 };
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    VkResult result = vkBeginCommandBuffer(command, &beginInfo);
    EZ_ASSERT(result == VK_SUCCESS, "Failed to begin recording command buffer!");

    // ownership aquisition
    VulkanFamilyGroup families = VUTIL_FindQueueFamilies(g_vupdt_renderer_ref->vulkan.core.general.gpu);
    if (g_vupdt_renderer_ref->vulkan.core.transfer.pending) {
        if (families.transfer.value != families.graphics.value) {
            VkBufferMemoryBarrier barriers[12] = { 0 };
            uint32_t count = 0;
            #define MAYBE_ACQUIRE(flag, buf) \
                if (g_vupdt_renderer_ref->vulkan.core.transfer.pending & (flag)) { \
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
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_VERTICES, g_vupdt_renderer_ref->vulkan.core.geometry.vertices.original.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_MATERIALS, g_vupdt_renderer_ref->vulkan.core.geometry.materials.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_LIGHTS, g_vupdt_renderer_ref->vulkan.core.geometry.lights.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_EMISSIVES, g_vupdt_renderer_ref->vulkan.core.geometry.emissives.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_ALIASES, g_vupdt_renderer_ref->vulkan.core.geometry.aliases.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_TRIANGLES, g_vupdt_renderer_ref->vulkan.core.geometry.triangles.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_SPLATS, g_vupdt_renderer_ref->vulkan.core.geometry.splats.original.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_NORMALS, g_vupdt_renderer_ref->vulkan.core.geometry.normals.original.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_TRANSFORMS, g_vupdt_renderer_ref->vulkan.core.geometry.transforms.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_POSES, g_vupdt_renderer_ref->vulkan.core.geometry.poses.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_SKINS, g_vupdt_renderer_ref->vulkan.core.geometry.skins.buffer)
            MAYBE_ACQUIRE(TRANSFER_ACQUIRE_UVS, g_vupdt_renderer_ref->vulkan.core.geometry.uvs.buffer)
            #undef MAYBE_ACQUIRE
            if (count > 0) vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, count, barriers, 0, NULL);
        }
        g_vupdt_renderer_ref->vulkan.core.transfer.pending = 0;
    }

    // bvh configuration
    BOOL queue_update_splats_bvh = FALSE;
    if (g_vupdt_renderer_ref->geometry.changes.update_bvh) {
        g_vupdt_renderer_ref->geometry.changes.update_bvh--;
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
            g_vupdt_renderer_ref->vulkan.core.context.pipeline.layout[i], \
            VK_SHADER_STAGE_COMPUTE_BIT, \
            0, sizeof(VulkanPushConstants), &pc);}
    PipelineFlags pflags = RendererCamera()->config.flags;
    if (PathTraceDebug(RendererCamera()->config.debug)) {
        pflags |= (PATHTRACE_SHADER_FLAG | TONEMAP_SHADER_FLAG);
        pflags &= ~OVERLAY_SHADER_FLAG;
    }
    size_t nativeshaders = g_vupdt_renderer_ref->vulkan.core.shaders.size - g_vupdt_renderer_ref->externals.size;
    for (size_t i = 0; i < g_vupdt_renderer_ref->vulkan.core.shaders.size; i++) {
        if (i < nativeshaders && !(pflags & (1u << i))) continue;

        if (i < nativeshaders && ((1u << i) & DENOISE_SHADER_FLAG)) {
            if (!DenoiseActive()) continue;
            uint32_t passes = DenoisePasses();
            uint32_t pixels = (uint32_t)g_vupdt_renderer_ref->dimensions.x * (uint32_t)g_vupdt_renderer_ref->dimensions.y;
            vkCmdBindPipeline(
                command,
                VK_PIPELINE_BIND_POINT_COMPUTE,
                g_vupdt_renderer_ref->vulkan.core.context.pipeline.pipeline[i]);
            vkCmdBindDescriptorSets(
                command,
                VK_PIPELINE_BIND_POINT_COMPUTE,
                g_vupdt_renderer_ref->vulkan.core.context.pipeline.layout[i],
                0,
                1,
                &(g_vupdt_renderer_ref->vulkan.core.context.renderdata.descriptors[i].sets[g_vupdt_renderer_ref->swapchain.index]),
                0,
                NULL);
            for (uint32_t pass = 0; pass < passes; pass++) {
                VulkanPushConstants pc = { pass, passes, 0, 0 };
                vkCmdPushConstants(
                    command,
                    g_vupdt_renderer_ref->vulkan.core.context.pipeline.layout[i],
                    VK_SHADER_STAGE_COMPUTE_BIT,
                    0, sizeof(VulkanPushConstants), &pc);
                vkCmdDispatch(command, ceil(pixels / ((float)INVOCATION_GROUP_SIZE)), 1, 1);
                VUTIL_RecordGeneralBarrier(command);
            }
            continue;
        }

        uint32_t invocations = (uint32_t)g_vupdt_renderer_ref->dimensions.x * (uint32_t)g_vupdt_renderer_ref->dimensions.y;
        uint32_t bvh_elements_size = !queue_update_splats_bvh ? g_vupdt_renderer_ref->geometry.splats.size : g_vupdt_renderer_ref->geometry.triangles.size;
        if (i >= nativeshaders) invocations = g_vupdt_renderer_ref->externals.data[i - nativeshaders].invocations;

        if ((1u << i) & VERTEX_SHADER_FLAG) {
            // vertex.comp also applies mesh descriptors to gaussian splats, but only when the acceleration structure
            // is being rebuilt (splats or descriptors changed) since the transformed splats are otherwise unchanged
            // normals are transformed per triangle (they have their own index space), so the triangle count bounds them
            uint32_t nverts = (uint32_t)g_vupdt_renderer_ref->geometry.vertices.size;
            uint32_t ntris = g_vupdt_renderer_ref->geometry.normals.size > 0 ? (uint32_t)g_vupdt_renderer_ref->geometry.triangles.size : 0;
            uint32_t nsplats = queue_update_splats_bvh ? (uint32_t)g_vupdt_renderer_ref->geometry.splats.size : 0;
            invocations = ntris > nverts ? (ntris > nsplats ? ntris : nsplats) : (nverts > nsplats ? nverts : nsplats);
            VulkanPushConstants pc = { (uint32_t)g_vupdt_renderer_ref->geometry.meshes.size, nverts, nsplats, ntris };
            vkCmdPushConstants(
                command,
                g_vupdt_renderer_ref->vulkan.core.context.pipeline.layout[i],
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
            g_vupdt_renderer_ref->vulkan.core.context.pipeline.pipeline[i]);
        vkCmdBindDescriptorSets(
            command,
            VK_PIPELINE_BIND_POINT_COMPUTE,
            g_vupdt_renderer_ref->vulkan.core.context.pipeline.layout[i],
            0,
            1,
            &(g_vupdt_renderer_ref->vulkan.core.context.renderdata.descriptors[i].sets[g_vupdt_renderer_ref->swapchain.index]),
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
        imgBarrier.image = g_vupdt_renderer_ref->vulkan.core.context.targets[g_vupdt_renderer_ref->swapchain.index].image;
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
        region.imageExtent = (VkExtent3D){ g_vupdt_renderer_ref->dimensions.x, g_vupdt_renderer_ref->dimensions.y, 1 };
        vkCmdCopyImageToBuffer(
            command,
            g_vupdt_renderer_ref->vulkan.core.context.targets[g_vupdt_renderer_ref->swapchain.index].image,
            VK_IMAGE_LAYOUT_GENERAL, g_vupdt_renderer_ref->vulkan.core.bridge[g_vupdt_renderer_ref->swapchain.index].buffer, 1, &region);
    }

    // Copy overlay ssbo back over
    {
        VkBufferMemoryBarrier bufferBarrier = {0};
        bufferBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        bufferBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        bufferBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        bufferBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bufferBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bufferBarrier.buffer = g_vupdt_renderer_ref->vulkan.core.context.renderdata.overlay_ssbos[g_vupdt_renderer_ref->swapchain.index].buffer;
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
            g_vupdt_renderer_ref->vulkan.core.context.renderdata.overlay_ssbos[g_vupdt_renderer_ref->swapchain.index].buffer,
            g_vupdt_renderer_ref->vulkan.core.context.renderdata.overlay_bridge[g_vupdt_renderer_ref->swapchain.index].buffer, 1, &copyRegion);
    }

    // End command
    result = vkEndCommandBuffer(command);
    if (result != VK_SUCCESS) {
        EZ_FATAL("Failed to record command!");
    }
    #undef _record_push_constants
}

void VUPDT_DescriptorSets(VulkanDescriptors* descriptors) {
    size_t num_shaders = g_vupdt_renderer_ref->vulkan.core.shaders.size;
    size_t safe = (g_vupdt_renderer_ref->swapchain.index + 1) % CPUSWAP_LENGTH;
    for (size_t i = 0; i < num_shaders; i++) {
        VulkanShader* shader = g_vupdt_renderer_ref->vulkan.core.shaders.data[i];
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
        vkUpdateDescriptorSets(g_vupdt_renderer_ref->vulkan.core.general.interface, vars, descriptorWrites, 0, NULL);
        EZ_FREE(bufferInfos);
        EZ_FREE(imageInfos);
        EZ_FREE(descriptorWrites);
    }
}

void VUPDT_DescriptorSetsAll(VulkanDescriptors* descriptors) {
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        VUPDT_DescriptorSets(descriptors);
        g_vupdt_renderer_ref->swapchain.index = (g_vupdt_renderer_ref->swapchain.index + 1) % CPUSWAP_LENGTH;
    }
}

void VUPDT_UniformBuffers(UBOArray* ubos) {
	// relative mouse coords
    Rectangle viewport_rec = GetViewportRec();
    Vector2 renderer_dimensions = g_vupdt_renderer_ref->dimensions;
    uint32_t mx = (uint32_t)-1;
    uint32_t my = (uint32_t)-1;
    Vector2 mouse = GetMousePosition();
    if (viewport_rec.width > 0.0f && viewport_rec.height > 0.0f && CheckCollisionPointRec(mouse, viewport_rec)) {
        float diffw = renderer_dimensions.x / viewport_rec.width;
        float diffh = renderer_dimensions.y / viewport_rec.height;
        float slice_w = diffw < diffh ? renderer_dimensions.x : renderer_dimensions.y * (viewport_rec.width / viewport_rec.height);
        float slice_h = diffh < diffw ? renderer_dimensions.y : renderer_dimensions.x * (viewport_rec.height / viewport_rec.width);
        float px = (renderer_dimensions.x - slice_w) / 2.0f + ((mouse.x - viewport_rec.x) / viewport_rec.width) * slice_w;
        float py = (renderer_dimensions.y - slice_h) / 2.0f + ((mouse.y - viewport_rec.y) / viewport_rec.height) * slice_h;
        if (px >= 0.0f && py >= 0.0f && px < renderer_dimensions.x && py < renderer_dimensions.y) {
            mx = (uint32_t)px;
            my = (uint32_t)py;
        }
    }

    // check for camera reset
    static SimpleCamera old_camera = { 0 };
    static PipelineFlags old_flags = 0;
    static int reset_count = 0;
    if (old_camera.fov == 0.0f) old_camera = RendererCamera()->core;
    if (old_flags == 0) old_flags = RendererCamera()->config.flags;

    static DebugConfig old_debug = DEBUG_NONE;
    DebugConfig debug = RendererCamera()->config.debug;
    if (debug != old_debug) {
        BOOL passive = (old_debug == DEBUG_NONE || old_debug == DEBUG_VARIANCE || old_debug == DEBUG_TRANSPORT_VARIANCE) &&
            (debug == DEBUG_NONE || debug == DEBUG_VARIANCE || debug == DEBUG_TRANSPORT_VARIANCE) &&
            (RendererCamera()->config.flags & PATHTRACE_SHADER_FLAG);
        if (!passive) RendererCamera()->config.reset = TRUE;
        old_debug = debug;
    }

    if (RendererCamera()->config.reset || old_flags != RendererCamera()->config.flags ||
        memcmp(&old_camera, &(RendererCamera()->core), sizeof(SimpleCamera)) != 0)
        reset_count = CPUSWAP_LENGTH;
    RendererCamera()->config.reset = FALSE;
    old_camera = RendererCamera()->core;
    old_flags = RendererCamera()->config.flags;
    BOOL cam_reset = reset_count != 0;
    if (reset_count > 0) reset_count--;
    if (cam_reset) g_vupdt_renderer_ref->stats.accumulation = 0;

    // exact sample count of the image this frame accumulates into, which the variance estimate depends on
    VarianceStats* vstats = g_vupdt_renderer_ref->stats.variance;
    size_t frame = g_vupdt_renderer_ref->swapchain.index;
    if (cam_reset)
        for (size_t i = 0; i < CPUSWAP_LENGTH; i++) vstats[i].samples = 0;
    if ((RendererCamera()->config.flags & PATHTRACE_SHADER_FLAG) || PathTraceDebug(debug))
        vstats[frame].submitted = cam_reset ? 1 : vstats[frame].submitted + 1;
    else
        vstats[frame].submitted = 0;

    // core uniform buffer
    {
        UniformBufferObject ubo = { 0 };
        SimpleCamera camera = RendererCamera()->core;
        glm_vec3_copy(camera.position, ubo.position);
        glm_vec3_copy(camera.look, ubo.look);
        glm_vec3_sub(ubo.look, ubo.position, ubo.look);
        glm_vec3_copy(camera.up, ubo.up);
        glm_vec3_normalize(ubo.up);
        glm_vec3_normalize(ubo.look);
        CameraUVW(camera, ubo.u, ubo.v, ubo.w);
        ubo.fov = glm_rad(camera.fov);
        ubo.width = g_vupdt_renderer_ref->dimensions.x;
        ubo.height = g_vupdt_renderer_ref->dimensions.y;
        ubo.triangles = g_vupdt_renderer_ref->geometry.triangles.size;
        ubo.splats = g_vupdt_renderer_ref->geometry.splats.size;
        ubo.viewport[0] = RequestingIgnoreScissor() ? ubo.width : g_vupdt_renderer_ref->viewport.x;
        ubo.viewport[1] = RequestingIgnoreScissor() ? ubo.height : g_vupdt_renderer_ref->viewport.y;
        ubo.emissives = g_vupdt_renderer_ref->geometry.emissives.size;
        ubo.frametime = RenderFrameTime();
        ubo.seed = rand();
        ubo.lights = g_vupdt_renderer_ref->geometry.lights.size;
        ubo.grid = (uint32_t)RendererCamera()->config.grid;
        ubo.reset = cam_reset;
        ubo.samples = (uint32_t)vstats[frame].submitted;
        ubo.direct = RendererCamera()->config.direct;
        ubo.whitepoint = RendererCamera()->config.whitepoint*RendererCamera()->config.whitepoint;
        ubo.gamma = RendererCamera()->config.gamma;
        ubo.swap = CPUSWAP_LENGTH;
        ubo.showdof = RendererCamera()->config.showdof;
        ubo.aperature = camera.aperature;
        ubo.focus = camera.focus;
        ubo.ortho = camera.ortho ? 1 : 0;
        ubo.orthosize = camera.orthosize > 1e-4f ? camera.orthosize : 1e-4f;
        ubo.normals = RendererCamera()->config.normals;
        ubo.directonly = RendererCamera()->config.directonly;
        ubo.scenelighting = RendererCamera()->config.scenelighting;
        ubo.scenelightingonly = RendererCamera()->config.scenelightingonly;
        ubo.scenelightshadows = RendererCamera()->config.scenelightshadows;
        ubo.debugmode = (uint32_t)RendererCamera()->config.debug;
        ubo.maxbounces = (uint32_t)RendererCamera()->config.maxbounces;
        ubo.maxsssbounces = (uint32_t)RendererCamera()->config.maxsssbounces;
        ubo.spectral = (uint32_t)RendererCamera()->config.spectral;
        ubo.screenspace = (uint32_t)RendererCamera()->config.screenspace;
        ubo.splatshadows = (uint32_t)RendererCamera()->config.splatshadows;
        ubo.denoise = (uint32_t)DenoiseActive();
        ubo.denoisepasses = DenoisePasses();
        ubo.denoisecolor = RendererCamera()->config.denoisecolor;
        ubo.denoisenormal = RendererCamera()->config.denoisenormal;
        ubo.denoisedepth = RendererCamera()->config.denoisedepth;
        ubo.splatocclusion = (uint32_t)RendererCamera()->config.splatocclusion;
        ubo.sssplats = (uint32_t)RendererCamera()->config.gsssenabled;
        ubo.sssexitlight = (uint32_t)RendererCamera()->config.exitsss;
        ubo.meshes = (uint32_t)g_vupdt_renderer_ref->geometry.meshes.size;
        memcpy(ubos->mapped[g_vupdt_renderer_ref->swapchain.index], &ubo, sizeof(UniformBufferObject));
    }

    // overlay uniform buffer
    {
        OverlayUniformBufferObject ubo = { 0 };
        ubo.mouse_x = mx;
        ubo.mouse_y = my;
		ubo.image_width = g_vupdt_renderer_ref->dimensions.x;
		ubo.image_height = g_vupdt_renderer_ref->dimensions.y;
        ubo.single_selected_tid = GetSelectedTriangle();
        ubo.single_selected_vid = GetSelectedVertex();
        ubo.divisor = RendererCamera()->config.flags & PATHTRACE_SHADER_FLAG ? CPUSWAP_LENGTH : 1;
        ubo.mode = GetOverlayMode();
        ubo.wireframe = (uint32_t)RendererCamera()->config.wireframe;
        ubo.light_base = (uint32_t)(g_vupdt_renderer_ref->geometry.triangles.size + g_vupdt_renderer_ref->geometry.splats.size);
        ubo.light_count = (uint32_t)g_vupdt_renderer_ref->geometry.lights.size;
        ubo.single_selected_lid = GetSelectedLight() < g_vupdt_renderer_ref->geometry.lights.size ? GetSelectedLight() : (uint32_t)-1;
        ubo.camera_base = ubo.light_base + ubo.light_count;
        ubo.primary_cid = (uint32_t)PrimaryCameraID();
        size_t selected_camera = GetSelectedCamera();
        ubo.single_selected_cid = selected_camera < MAX_CAMERA_GLYPHS ? (uint32_t)selected_camera : (uint32_t)-1;
        if (ubo.mode == CAMERA_SELECT_MODE) {
            size_t ncams = NumCameras();
            if (ncams > MAX_CAMERA_GLYPHS) ncams = MAX_CAMERA_GLYPHS;
            ubo.camera_count = (uint32_t)ncams;
            for (size_t i = 0; i < ncams; i++) {
                SceneCamera* cam = GetCamera(i);
                vec3 u, v, w;
                CameraUVW(cam->core, u, v, w);
                float halffov = glm_rad(cam->core.fov) * 0.5f;
                if (halffov < 0.05f) halffov = 0.05f;
                if (halffov > 1.31f) halffov = 1.31f;
                float aspect = cam->config.resolution.y > 0.0f ? cam->config.resolution.x / cam->config.resolution.y : 1.0f;
                vec4 glyph[4];
                glm_vec4(cam->core.position, tanf(halffov), glyph[0]);
                glm_vec4(u, aspect, glyph[1]);
                glm_vec4(v, cam->core.ortho ? 1.0f : 0.0f, glyph[2]);
                glm_vec4(w, 0.0f, glyph[3]);
                memcpy(&(ubo.camera_glyphs[i * 4]), glyph, sizeof(glyph));
            }
        } else {
            ubo.camera_count = 0;
        }
        ubo.hovered_tstart = 1;
        ubo.hovered_sstart = 1;
        ubo.selected_tstart = 1;
        ubo.selected_sstart = 1;
        size_t hovered = HoveredObject();
        size_t selected = GetSelectedObject();
        if (hovered != (size_t)-1) {
            MeshDescriptor* md = MeshReference(hovered);
            if (!(md->tend < md->tstart || md->tend == (TriangleID)-1)) {
                ubo.hovered_tstart = md->tstart;
                ubo.hovered_tend = md->tend;
            }
            if (!(md->send < md->sstart || md->send == (uint32_t)-1)) {
                ubo.hovered_sstart = NumTriangles() + md->sstart;
                ubo.hovered_send = NumTriangles() + md->send;
            }
        }
        if (selected != (size_t)-1) {
            MeshDescriptor* md = MeshReference(selected);
            if (!(md->tend < md->tstart || md->tend == (TriangleID)-1)) {
                ubo.selected_tstart = md->tstart;
                ubo.selected_tend = md->tend;
            }
            if (!(md->send < md->sstart || md->send == (uint32_t)-1)) {
                ubo.selected_sstart = NumTriangles() + md->sstart;
                ubo.selected_send = NumTriangles() + md->send;
            }
        }
        ubo.weight_bone = (uint32_t)-1;
        RigWeightOverlay(&ubo.weight_bone, &ubo.weight_tstart, &ubo.weight_tend, &ubo.weight_vstart, &ubo.weight_skinstart);
        memcpy(ubos->overlay_mapped[g_vupdt_renderer_ref->swapchain.index], &ubo, sizeof(OverlayUniformBufferObject));
    }

    // geometry uniform buffer
    {
        GeometryUniformBufferObject ubo = { 0 };
        glm_vec3_copy(g_vupdt_renderer_ref->geometry.bounds.min, ubo.minBB);
        glm_vec3_copy(g_vupdt_renderer_ref->geometry.bounds.max, ubo.maxBB);
        memcpy(ubos->geometry_mapped[g_vupdt_renderer_ref->swapchain.index], &ubo, sizeof(GeometryUniformBufferObject));
    }

    // simulation uniform buffer
    {
        SimulationUniformBufferObject ubo = { 0 };
        ubo.minBB[0] = -(float)(g_vupdt_renderer_ref->geometry.fluid.width) * 0.5f;
        ubo.minBB[1] = -(float)(g_vupdt_renderer_ref->geometry.fluid.height) * 0.5f;
        ubo.minBB[2] = -(float)(g_vupdt_renderer_ref->geometry.fluid.length) * 0.5f;
        ubo.maxBB[0] = (float)(g_vupdt_renderer_ref->geometry.fluid.width) * 0.5f;
        ubo.maxBB[1] = (float)(g_vupdt_renderer_ref->geometry.fluid.height) * 0.5f;
        ubo.maxBB[2] = (float)(g_vupdt_renderer_ref->geometry.fluid.length) * 0.5f;
        ubo.style = g_vupdt_renderer_ref->geometry.fluid.style;
        memcpy(ubos->simulation_mapped[g_vupdt_renderer_ref->swapchain.index], &ubo, sizeof(SimulationUniformBufferObject));
    }
}

void VUPDT_SetVulkanUpdateContext(Renderer* renderer) {
	g_vupdt_renderer_ref = renderer;
}

