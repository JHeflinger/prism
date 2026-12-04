#include "renderer.h"
#include "renderer/vulkan/vupdate.h"
#include "renderer/vulkan/vutils.h"
#include "renderer/vulkan/vclean.h"
#include "renderer/vulkan/vinit.h"
#include "renderer/animation.h"
#include "renderer/geometry.h"
#include "renderer/simulator.h"
#include "renderer/overlay.h"
#include "renderer/trainer.h"
#include "renderer/subsurface.h"
#include "renderer/texture.h"
#include "renderer/rmath.h"
#include "renderer/rig.h"
#include "ui/panels/edit.h"
#include <core/config.h>
#include <util/logger.h>
#include <GLFW/glfw3.h>
#include <time.h>

static Renderer g_renderer = { 0 };
static Vector2 g_override_resolution = { 0 };
static float g_rft = 0.0f;
static BOOL g_renderer_init = FALSE;

Renderer* RawRendererRef() {
    return &g_renderer;
}

PipelineFlags GetPipelineFlags() {
    return RendererCamera()->config.flags;
}

void SetPipelineFlags(PipelineFlags flags) {
    RendererCamera()->config.flags = flags;
}

void SetViewportSlice(size_t w, size_t h) {
    const float fw = (float)w;
    const float fh = (float)h;
    const float diffw = g_renderer.dimensions.x / fw;
    const float diffh = g_renderer.dimensions.y / fh;
    const float psuedo_w = diffw < diffh ? g_renderer.dimensions.x : g_renderer.dimensions.y * (fw / fh);
    const float psuedo_h = diffh < diffw ? g_renderer.dimensions.y : g_renderer.dimensions.x * (fh / fw);
    g_renderer.viewport = (Vector2) { ceil(psuedo_w), ceil(psuedo_h) };
}

void OverrideResolution(size_t x, size_t y) {
	g_override_resolution = (Vector2){ x, y };
}

BOOL ResizeRenderer(size_t width, size_t height) {
    if (!g_renderer_init) {
        OverrideResolution(width, height);
        return TRUE;
    }
    if (width == 0 || height == 0) {
        logwarn("Cannot resize renderer to %zux%zu - dimensions must be non-zero", width, height);
        return FALSE;
    }
    if (width == (size_t)g_renderer.dimensions.x && height == (size_t)g_renderer.dimensions.y) return TRUE;
    if (TrainingScenePhaseNow() == TRAINSCENE_CAPTURING) {
        logwarn("Cannot resize renderer while training views are being captured");
        return FALSE;
    }
    VkPhysicalDeviceProperties props = { 0 };
    vkGetPhysicalDeviceProperties(g_renderer.vulkan.core.general.gpu, &props);
    if (width > props.limits.maxImageDimension2D || height > props.limits.maxImageDimension2D) {
        logwarn("Cannot resize renderer to %zux%zu - GPU supports at most %u pixels per side",
            width, height, props.limits.maxImageDimension2D);
        return FALSE;
    }
    VkDevice device = g_renderer.vulkan.core.general.interface;
    vkDeviceWaitIdle(device);
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        VUTIL_DestroyImage(g_renderer.vulkan.core.context.targets[i]);
        VUTIL_DestroyImage(g_renderer.vulkan.core.context.hdr[i]);
        VUTIL_DestroyBuffer(g_renderer.vulkan.core.context.renderdata.ssbos[i]);
        UnloadRenderTexture(g_renderer.swapchain.target[i]);
    }
    VCLEAN_DenoiseTargets(&(g_renderer.vulkan.core.context));
    VCLEAN_Bridge(g_renderer.vulkan.core.bridge);
    g_renderer.dimensions = (Vector2){ (float)width, (float)height };
    g_renderer.pixels = width * height;
    BOOL result =
        VINIT_TargetsHDR(g_renderer.vulkan.core.context.hdr) &&
        VINIT_Targets(g_renderer.vulkan.core.context.targets) &&
        VINIT_DenoiseTargets(&(g_renderer.vulkan.core.context)) &&
        VINIT_ShaderStorageBuffers(g_renderer.vulkan.core.context.renderdata.ssbos) &&
        VINIT_Bridge(g_renderer.vulkan.core.bridge);
    EZ_ASSERT(result, "Failed to rebuild renderer resources at %zux%zu", width, height);
    size_t bytes = width * height * 4;
    VkMappedMemoryRange flush[CPUSWAP_LENGTH] = { 0 };
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        memset(g_renderer.swapchain.reference[i], 0, bytes);
        flush[i].sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        flush[i].memory = g_renderer.vulkan.core.bridge[i].memory;
        flush[i].offset = 0;
        flush[i].size = VK_WHOLE_SIZE;
    }
    vkFlushMappedMemoryRanges(device, CPUSWAP_LENGTH, flush);
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        g_renderer.swapchain.target[i] = LoadRenderTexture(width, height);
        EZ_ASSERT(IsRenderTextureValid(g_renderer.swapchain.target[i]), "Unable to load target texture");
        glBindTexture(GL_TEXTURE_2D, g_renderer.swapchain.target[i].texture.id);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, g_renderer.swapchain.reference[i]);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    VUPDT_DescriptorSetsAll(g_renderer.vulkan.core.context.renderdata.descriptors);
    SetViewportSlice(width, height);
    RendererCamera()->config.reset = TRUE;
    loginfo("Renderer resolution set to %zux%zu", width, height);
    return TRUE;
}

void InitializeRenderer() {
    g_renderer_init = TRUE;

	// init rand
	srand(time(NULL));

    // init the deformation solver
    InitializeDeformation();

    // default camera
    SubmitNamedCamera(DefaultCamera(), "Default");

    // initialize sim
    InitializeSimulation();

    // initialize min/max BB
    SETVEC3(g_renderer.geometry.bounds.min, FLT_MAX, FLT_MAX, FLT_MAX);
    SETVEC3(g_renderer.geometry.bounds.max, -FLT_MAX, -FLT_MAX, -FLT_MAX);

    // set up dimensions
    g_renderer.dimensions = (Vector2){
		g_override_resolution.x == 0 ? CONFGET(Float, "default_render_width", GetScreenWidth()) : g_override_resolution.x,
		g_override_resolution.y == 0 ? CONFGET(Float, "default_render_height", GetScreenHeight()) : g_override_resolution.y };
    g_renderer.pixels = (size_t)g_renderer.dimensions.x * (size_t)g_renderer.dimensions.y;

    // initialize vulkan resources
	VUTIL_SetVulkanUtilsContext(&g_renderer);
	VINIT_SetVulkanInitContext(&g_renderer);
	VUPDT_SetVulkanUpdateContext(&g_renderer);
	VCLEAN_SetVulkanCleanContext(&g_renderer);
	BOOL result = VINIT_Vulkan(&(g_renderer.vulkan));
	EZ_ASSERT(result, "Failed to initialize vulkan");

    // set up cpu swap
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
	    g_renderer.swapchain.target[i] = LoadRenderTexture(g_renderer.dimensions.x, g_renderer.dimensions.y);
	    EZ_ASSERT(IsRenderTextureValid(g_renderer.swapchain.target[i]), "Unable to load target texture");
    }

    // configure stat profiler
    ez_configure_profile(&(g_renderer.stats.profile), "Renderer", 10);

    // configure GPU stat cache
    g_renderer.stats.cache.update_interval = 1.0;
    PollGPUCache(TRUE);

    // default material
    SubmitDefaultMaterial();

    // set overlay context
    SetOverlayContext(&g_renderer);
}

void DestroyRenderer() {
    // clean geometry
    ClearScene(TRUE);
    CleanManifoldMesh(&(g_renderer.geometry.manifold));
    CleanGeometryOperations();
    CleanDeformation();

    // destroy vulkan resources
    VCLEAN_Vulkan(&(g_renderer.vulkan));

    // unload cpu swap textures
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++)
	    UnloadRenderTexture(g_renderer.swapchain.target[i]);

    // clean externals
    ARRLIST_ShaderLocation_clear(&(g_renderer.externals));
    for (size_t i = 0; i < g_renderer.ebuffers.size; i++)
        if (g_renderer.ebuffers.data[i].size != 0)
            EZ_FREE(g_renderer.ebuffers.data[i].data);
    ARRLIST_ShaderBuffer_clear(&(g_renderer.ebuffers));
}

void Render() {
    static BOOL async_update = TRUE;
    static size_t dupdate_queue = 0;
	size_t new_ind = (g_renderer.swapchain.index + 1) % CPUSWAP_LENGTH;
    BOOL resized_buffers = FALSE;
    BOOL is_transferring = FALSE;
    BOOL is_pathtraciing = RendererCamera()->config.flags & PATHTRACE_SHADER_FLAG;

    // update calculated sizes
    g_renderer.geometry.maxprimitives = g_renderer.geometry.triangles.size + g_renderer.geometry.splats.size;
    g_renderer.geometry.mostprimitives = g_renderer.geometry.triangles.size > g_renderer.geometry.splats.size ? g_renderer.geometry.triangles.size : g_renderer.geometry.splats.size;

    // update external buffers
    for (size_t i = 0; i < g_renderer.ebuffers.size; i++) {
        if (g_renderer.ebuffers.data[i].update) {
            g_renderer.ebuffers.data[i].update = FALSE;
            VUPDT_ExternalBuffer(&(g_renderer.ebuffers.data[i]));
        }
    }

    // animations
    g_renderer.geometry.changes.update_poses |= PlayAnimations(&(g_renderer.geometry));

    // emissive alias refresh
    BOOL updated_emissives = FALSE;
    if (g_renderer.geometry.changes.refresh_emissives && is_pathtraciing) {
        g_renderer.geometry.changes.refresh_emissives = FALSE;
        ARRLIST_TriangleID_wipe(&(g_renderer.geometry.emissives));
        for (size_t i = 0; i < g_renderer.geometry.triangles.size; i++)
            if (MaterialReference(TriangleReference(i)->material)->emission[0] != 0.0f ||
                MaterialReference(TriangleReference(i)->material)->emission[1] != 0.0f ||
                MaterialReference(TriangleReference(i)->material)->emission[2] != 0.0f)
                ARRLIST_TriangleID_add(&(g_renderer.geometry.emissives), i);
        UpdateEmissives();
    }
    if (g_renderer.geometry.changes.update_emissives && is_pathtraciing) {
        g_renderer.geometry.changes.update_emissives = FALSE;
        updated_emissives = TRUE;
        ARRLIST_EmissionAlias_wipe(&(g_renderer.geometry.aliases));
        float total = 0.0f;
        size_t ns = 0;
        size_t nl = 0;
        float* areas = EZ_ALLOC(g_renderer.geometry.emissives.size, sizeof(float));
        float* q = EZ_ALLOC(g_renderer.geometry.emissives.size, sizeof(float));
        size_t* small = EZ_ALLOC(g_renderer.geometry.emissives.size, sizeof(size_t));
        size_t* large = EZ_ALLOC(g_renderer.geometry.emissives.size, sizeof(size_t));
        for (size_t i = 0; i < g_renderer.geometry.emissives.size; i++) {
            Triangle* triangle = TriangleReference(g_renderer.geometry.emissives.data[i]);
            mat4 transform = { 0 };
            if (!FindTriangleTransform(g_renderer.geometry.emissives.data[i], transform)) continue;
            float area = Luminance(g_renderer.geometry.materials.data[triangle->material].emission) * TriangleTransformedArea(VertexReference(triangle->a), VertexReference(triangle->b), VertexReference(triangle->c), transform);
            total += area;
            areas[i] = area;
        }
        for (size_t i = 0; i < g_renderer.geometry.emissives.size; i++) {
            EmissionAlias alias = { 0 };
            alias.pmf = areas[i] / total;
            q[i] = alias.pmf * (float)(g_renderer.geometry.emissives.size);
            if (q[i] < 1.0f) small[ns++] = i;
            else large[nl++] = i;
            ARRLIST_EmissionAlias_add(&(g_renderer.geometry.aliases), alias);
        }
        while (ns && nl) {
            size_t s = small[--ns];
            size_t l = large[nl - 1];
            g_renderer.geometry.aliases.data[s].probability = q[s];
            g_renderer.geometry.aliases.data[s].alias = (uint32_t)l;
            q[l] -= 1.0f - q[s];
            if (q[l] < 1.0f) {
                nl--;
                small[ns++] = l;
            }
        }
        while (nl) {
            size_t l = large[--nl];
            g_renderer.geometry.aliases.data[l].probability = 1.0f;
            g_renderer.geometry.aliases.data[l].alias = (uint32_t)l;
        }
        while (ns) {
            size_t s = small[--ns];
            g_renderer.geometry.aliases.data[s].probability = 1.0f;
            g_renderer.geometry.aliases.data[s].alias = (uint32_t)s;
        }
        EZ_FREE(areas);
        EZ_FREE(q);
        EZ_FREE(small);
        EZ_FREE(large);
    }
    BOOL upload_emissives = updated_emissives;

    // helpers for readability
    #define TRANSFER_UPDATE(cname, sname, gname, gsname, oname, vname, tri) { \
        if (g_renderer.geometry.changes.update_##cname) { \
            g_renderer.geometry.changes.update_##cname = FALSE; \
            if (g_renderer.geometry.changes.max_##sname != gname) { \
                g_renderer.geometry.changes.max_##sname = gname; \
                if (!resized_buffers) { \
                    resized_buffers = TRUE; \
                    if (is_transferring) VUTIL_EndTransferCommands(); \
                    is_transferring = TRUE; \
                    VUTIL_BeginTransferCommands(); \
                    vkDeviceWaitIdle(g_renderer.vulkan.core.general.interface); \
                } \
                VCLEAN_##vname(&(g_renderer.vulkan.core.geometry.oname)); \
                VINIT_##vname(&(g_renderer.vulkan.core.geometry.oname)); \
                if (tri) { \
                    VCLEAN_BVH(&(g_renderer.vulkan.core.geometry.bvh)); \
                    VINIT_BVH(&(g_renderer.vulkan.core.geometry.bvh)); \
                } \
            } else { \
                if (g_renderer.geometry.changes.num_##sname != gsname) { \
                    dupdate_queue = CPUSWAP_LENGTH; \
                    g_renderer.geometry.changes.num_##sname = gsname; \
                } \
                if (!is_transferring) { is_transferring = TRUE; VUTIL_BeginTransferCommands(); } \
                VUPDT_##vname(&(g_renderer.vulkan.core.geometry.oname)); \
            } \
            if (tri) upload_emissives = TRUE; \
        } \
    }

    // update render frame time;
    g_rft += GetFrameTime() / ((float)(RendererCamera()->config.multiplier));

    // ARAP pose saving
    if (g_renderer.geometry.changes.update_triangles) SavePose();

    // detect changes in described data
    if (async_update) {
        // profile for stats
        ez_begin_profile(&(g_renderer.stats.profile));

        // recompute min/max
        if (g_renderer.geometry.changes.update_meshes || g_renderer.geometry.changes.update_vertices || g_renderer.geometry.changes.update_splats) {
            SETVEC3(g_renderer.geometry.bounds.min, FLT_MAX, FLT_MAX, FLT_MAX);
            SETVEC3(g_renderer.geometry.bounds.max, -FLT_MAX, -FLT_MAX, -FLT_MAX);
            for (size_t i = 0; i < g_renderer.geometry.meshes.size; i++) {
                MeshDescriptor* md = MeshReference(i);
                if (md->disabled) continue;
                vec3 center, extents, worldcenter, worldextents, worldmin, worldmax;
                mat4 transform;
                mat3 m3;
                memcpy(transform, md->transform, sizeof(mat4));
                memcpy(center, md->center, sizeof(vec3));
                memcpy(extents, md->extents, sizeof(vec3));
                glm_mat4_mulv3(transform, center, 1.0f, worldcenter);
                glm_mat4_pick3(transform, m3);
                for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) m3[r][c] = fabsf(m3[r][c]);
                worldextents[0] =
                    m3[0][0] * extents[0] +
                    m3[0][1] * extents[1] +
                    m3[0][2] * extents[2];
                worldextents[1] =
                    m3[1][0] * extents[0] +
                    m3[1][1] * extents[1] +
                    m3[1][2] * extents[2];
                worldextents[2] =
                    m3[2][0] * extents[0] +
                    m3[2][1] * extents[1] +
                    m3[2][2] * extents[2];
                glm_vec3_sub(worldcenter, worldextents, worldmin);
                glm_vec3_add(worldcenter, worldextents, worldmax);
                glm_vec3_minv(worldmin, g_renderer.geometry.bounds.min, g_renderer.geometry.bounds.min);
                glm_vec3_maxv(worldmax, g_renderer.geometry.bounds.max, g_renderer.geometry.bounds.max);
            }
        }

        // set bvh reconstruction
        if (g_renderer.geometry.changes.update_vertices ||
            g_renderer.geometry.changes.update_triangles ||
            g_renderer.geometry.changes.update_meshes ||
            g_renderer.geometry.changes.update_poses ||
            g_renderer.geometry.changes.update_splats)
            g_renderer.geometry.changes.update_bvh = CPUSWAP_LENGTH;
        if (RendererCamera()->config.screenspace)
            g_renderer.geometry.changes.update_bvh = CPUSWAP_LENGTH * 2; // double, so if we turn off itll update bvh back to original

        // transfer updates
        TRANSFER_UPDATE(normals, normals, g_renderer.geometry.normals.maxsize, g_renderer.geometry.normals.size, normals, Normals, FALSE);
        TRANSFER_UPDATE(uvs, uvs, g_renderer.geometry.uvs.maxsize, g_renderer.geometry.uvs.size, uvs, UVs, FALSE);
        TRANSFER_UPDATE(vertices, vertices, g_renderer.geometry.vertices.maxsize, g_renderer.geometry.vertices.size, vertices, Vertices, FALSE);
        TRANSFER_UPDATE(triangles, triangles, g_renderer.geometry.triangles.maxsize, g_renderer.geometry.triangles.size, triangles, Triangles, TRUE);
        TRANSFER_UPDATE(splats, splats, g_renderer.geometry.splats.maxsize, g_renderer.geometry.splats.size, splats, Splats, TRUE);
        TRANSFER_UPDATE(materials, materials, g_renderer.geometry.materials.maxsize, g_renderer.geometry.materials.size, materials, Materials, FALSE);
        TRANSFER_UPDATE(lights, lights, g_renderer.geometry.lights.maxsize, g_renderer.geometry.lights.size, lights, Lights, FALSE);
        TRANSFER_UPDATE(simulation, sim_size, SimSize(g_renderer.geometry.fluid), SimSize(g_renderer.geometry.fluid), fluid, Simulation, FALSE);
        TRANSFER_UPDATE(meshes, meshes, g_renderer.geometry.meshes.maxsize, g_renderer.geometry.meshes.size, transforms, Transforms, FALSE);
        TRANSFER_UPDATE(skins, skins, g_renderer.geometry.skins.maxsize, g_renderer.geometry.skins.size, skins, Skins, FALSE);
        TRANSFER_UPDATE(poses, poses, g_renderer.geometry.poses.maxsize, g_renderer.geometry.poses.size, poses, Poses, FALSE);

        // upload emissives if needed
        if (upload_emissives) {
            if (g_renderer.geometry.changes.max_emissives != g_renderer.geometry.emissives.maxsize ||
                g_renderer.geometry.changes.max_aliases != g_renderer.geometry.aliases.maxsize) {
                g_renderer.geometry.changes.max_emissives = g_renderer.geometry.emissives.maxsize;
                g_renderer.geometry.changes.max_aliases = g_renderer.geometry.aliases.maxsize;
                if (!resized_buffers) {
                    resized_buffers = TRUE;
                    if (is_transferring) VUTIL_EndTransferCommands();
                    is_transferring = TRUE;
                    VUTIL_BeginTransferCommands();
                    vkDeviceWaitIdle(g_renderer.vulkan.core.general.interface);
                }
                VCLEAN_Emissives(&(g_renderer.vulkan.core.geometry.emissives));
                VINIT_Emissives(&(g_renderer.vulkan.core.geometry.emissives));
                VCLEAN_Aliases(&(g_renderer.vulkan.core.geometry.aliases));
                VINIT_Aliases(&(g_renderer.vulkan.core.geometry.aliases));
            } else {
                if (g_renderer.geometry.changes.num_emissives != g_renderer.geometry.emissives.size) {
                    dupdate_queue = CPUSWAP_LENGTH;
                    g_renderer.geometry.changes.num_emissives = g_renderer.geometry.emissives.size;
                }
                if (!is_transferring) { is_transferring = TRUE; VUTIL_BeginTransferCommands(); }
                VUPDT_Emissives(&(g_renderer.vulkan.core.geometry.emissives));
                VUPDT_Aliases(&(g_renderer.vulkan.core.geometry.aliases));
            }
        }

        // dispatch transfer commands
        if (is_transferring) VUTIL_EndTransferCommands();

        // subsurface clouds
        if (SubsurfaceNeedsUpdate()) {
            VUPDT_Subsurface(&(g_renderer.vulkan.core.geometry.gsss));
            resized_buffers = TRUE;
        }

        // textures
        if (TexturesNeedUpdate()) {
            VUPDT_Textures(&(g_renderer.vulkan.core.geometry.textures));
            resized_buffers = TRUE;
            RendererCamera()->config.reset = TRUE;
        }

        // update all descriptor sets if needed
        if (resized_buffers) {
            dupdate_queue = 0;
            VUPDT_DescriptorSetsAll(g_renderer.vulkan.core.context.renderdata.descriptors);
        }

        // update only required descriptors if needed
        if (dupdate_queue > 0) {
            size_t oldind = g_renderer.swapchain.index;
            g_renderer.swapchain.index = new_ind;
            VUPDT_DescriptorSets(g_renderer.vulkan.core.context.renderdata.descriptors);
            g_renderer.swapchain.index = oldind;
            dupdate_queue--;
        }

        // update uniform buffers
        VUPDT_UniformBuffers(&(g_renderer.vulkan.core.context.renderdata.ubos));

        // reset renderer frame time
        g_rft = 0.0f;

        // reset command buffer and record it
        vkResetCommandBuffer(g_renderer.vulkan.core.scheduler.commands.commands[g_renderer.swapchain.index], 0);
        VUPDT_RecordCommand(g_renderer.vulkan.core.scheduler.commands.commands[g_renderer.swapchain.index]);

        // submit command buffer
        uint64_t waitVal = g_renderer.vulkan.core.transfer.signal;
        VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
        g_renderer.vulkan.core.scheduler.signal++;
        uint64_t graphicsSignalVal = g_renderer.vulkan.core.scheduler.signal;
        VkTimelineSemaphoreSubmitInfo tsi = { 0 };
        tsi.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
        tsi.waitSemaphoreValueCount = 1;
        tsi.pWaitSemaphoreValues = &waitVal;
        tsi.signalSemaphoreValueCount = 1;
        tsi.pSignalSemaphoreValues = &graphicsSignalVal;
        VkSubmitInfo submitInfo = { 0 };
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.pNext = &tsi;
        submitInfo.waitSemaphoreCount = 1;
        submitInfo.pWaitSemaphores = &g_renderer.vulkan.core.transfer.semaphore;
        submitInfo.pWaitDstStageMask = &waitStage;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &(g_renderer.vulkan.core.scheduler.commands.commands[g_renderer.swapchain.index]);
        submitInfo.signalSemaphoreCount = 1;
        submitInfo.pSignalSemaphores = &g_renderer.vulkan.core.scheduler.semaphore; 
        VkResult result = vkQueueSubmit(g_renderer.vulkan.core.scheduler.queue, 1, &submitInfo, g_renderer.vulkan.core.scheduler.syncro.fences[g_renderer.swapchain.index]);
        EZ_ASSERT(result == VK_SUCCESS, "failed to submit draw command buffer!");
    }

    // wait for and reset rendering fence
    if (!RendererCamera()->config.async || RendererCamera()->config.multiplier > 1)
        vkWaitForFences(g_renderer.vulkan.core.general.interface, 1, &(g_renderer.vulkan.core.scheduler.syncro.fences[new_ind]), VK_TRUE, UINT64_MAX);
    if (vkGetFenceStatus(g_renderer.vulkan.core.general.interface, g_renderer.vulkan.core.scheduler.syncro.fences[new_ind]) == VK_SUCCESS) {
        VkMappedMemoryRange invalidate[2] = { { 0 }, { 0 } };
        invalidate[0].sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        invalidate[0].memory = g_renderer.vulkan.core.bridge[new_ind].memory;
        invalidate[0].offset = 0;
        invalidate[0].size = VK_WHOLE_SIZE;
        invalidate[1].sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        invalidate[1].memory = g_renderer.vulkan.core.context.renderdata.overlay_bridge[new_ind].memory;
        invalidate[1].offset = 0;
        invalidate[1].size = VK_WHOLE_SIZE;
        vkInvalidateMappedMemoryRanges(g_renderer.vulkan.core.general.interface, 2, invalidate);

        // copy overlay results to host (from the buffer this frame's copy wrote into)
        memcpy((void*)ExposedOverlaySSBO(), g_renderer.vulkan.core.context.renderdata.overlay_mapped[new_ind], sizeof(OverlaySSBO));

        {
            OverlaySSBO* measured = ExposedOverlaySSBO();
            VarianceStats* vstats = &(g_renderer.stats.variance[new_ind]);
            vstats->samples = 0;
            if (vstats->submitted >= 2 && measured->variance_pixels > 0) {
                float variance_sum, noise_sum;
                memcpy(&variance_sum, &(measured->variance_bits), sizeof(float));
                memcpy(&noise_sum, &(measured->noise_bits), sizeof(float));
                vstats->variance = variance_sum / (float)measured->variance_pixels;
                vstats->noise = noise_sum / (float)measured->variance_pixels;
                vstats->samples = vstats->submitted;
            }
        }

        // reset fences and update swapchain index
        vkResetFences(g_renderer.vulkan.core.general.interface, 1, &(g_renderer.vulkan.core.scheduler.syncro.fences[new_ind]));
        g_renderer.swapchain.index = new_ind;
        async_update = TRUE;

        // update render target
        glBindTexture(GL_TEXTURE_2D, g_renderer.swapchain.target[new_ind].texture.id);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, g_renderer.dimensions.x, g_renderer.dimensions.y, GL_RGBA, GL_UNSIGNED_BYTE, g_renderer.swapchain.reference[new_ind]);
        glBindTexture(GL_TEXTURE_2D, 0);

        // end profiling
        ez_end_profile(&(g_renderer.stats.profile));
        g_renderer.stats.accumulation++;
    } else {
        async_update = FALSE;
    }

    // resize resolution if needed
    Vector2 targetres = RendererCamera()->config.resolution;
    if (g_renderer.dimensions.x != targetres.x || g_renderer.dimensions.y != targetres.y) {
        ResizeRenderer(targetres.x, targetres.y);
    }

    #undef TRANSFER_UPDATE
}

static void DrawHelper(float x, float y, float w, float h, float maxw, float maxh) {
    ClearBackground(BLACK);
    BeginBlendMode(BLEND_ADDITIVE);
    float diffw = g_renderer.dimensions.x / w;
    float diffh = g_renderer.dimensions.y / h;
    float psuedo_w = diffw < diffh ? g_renderer.dimensions.x : g_renderer.dimensions.y * (w / h);
    float psuedo_h = diffh < diffw ? g_renderer.dimensions.y : g_renderer.dimensions.x * (h / w);
    if (RendererCamera()->config.flags & PATHTRACE_SHADER_FLAG) {
        for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
            DrawTexturePro(
                g_renderer.swapchain.target[i].texture,
                (Rectangle){
                    (g_renderer.swapchain.target[i].texture.width / 2.0f) - (psuedo_w/2.0f),
                    (g_renderer.swapchain.target[i].texture.height / 2.0f) - (psuedo_h/2.0f),
                    psuedo_w,
                    psuedo_h },
                (Rectangle){ x, y, w, h },
                (Vector2){ 0, 0 },
                0.0f,
                WHITE);
        }
    } else {
        DrawTexturePro(
            g_renderer.swapchain.target[g_renderer.swapchain.index].texture,
            (Rectangle){
                (g_renderer.swapchain.target[g_renderer.swapchain.index].texture.width / 2.0f) - (psuedo_w/2.0f),
                (g_renderer.swapchain.target[g_renderer.swapchain.index].texture.height / 2.0f) - (psuedo_h/2.0f),
                psuedo_w,
                psuedo_h },
            (Rectangle){ x, y, w, h},
            (Vector2){ 0, 0 },
            0.0f,
            WHITE);
    }
    EndBlendMode();
}

void Draw(float x, float y, float w, float h) {
    DrawHelper(x, y, w, h, (float)GetScreenWidth(), (float)GetScreenHeight());
}

float RenderTime() {
    return ez_profile_result(&(g_renderer.stats.profile));
}

Vector2 RenderResolution() {
    return g_renderer.dimensions;
}

RendererConfig* RenderConfig() {
    return &(RendererCamera()->config);
}

Geometry* RendererGeometry() {
    return &(g_renderer.geometry);
}

float RenderFrameTime() {
    return g_rft;
}

void SaveViewportRender(const char* filepath) {
    Rectangle r = GetViewportRec();
	RenderTexture rt = LoadRenderTexture(r.width, r.height);
    BeginTextureMode(rt);
    DrawHelper(0, 0, r.width, r.height, g_renderer.dimensions.x, g_renderer.dimensions.y);
    EndTextureMode();
    Image image = LoadImageFromTexture(rt.texture);
    ImageFlipVertical(&image);
    ExportImage(image, filepath);
    UnloadImage(image);
    UnloadRenderTexture(rt);
}

void SaveRender(const char* filepath) {
	RenderTexture rt = LoadRenderTexture(g_renderer.dimensions.x, g_renderer.dimensions.y);
    BeginTextureMode(rt);
    DrawHelper(0, 0, -g_renderer.dimensions.x, g_renderer.dimensions.y, g_renderer.dimensions.x, g_renderer.dimensions.y);
    EndTextureMode();
    Image image = LoadImageFromTexture(rt.texture);
    ExportImage(image, filepath);
    UnloadImage(image);
    UnloadRenderTexture(rt);
}

Image RenderToImage() {
	RenderTexture rt = LoadRenderTexture(g_renderer.dimensions.x, g_renderer.dimensions.y);
    BeginTextureMode(rt);
    DrawHelper(0, 0, -g_renderer.dimensions.x, g_renderer.dimensions.y, g_renderer.dimensions.x, g_renderer.dimensions.y);
    EndTextureMode();
    Image image = LoadImageFromTexture(rt.texture);
    UnloadRenderTexture(rt);
    return image;
}

BOOL CaptureRender(uint8_t* rgba) {
    const int w = (int)g_renderer.dimensions.x;
    const int h = (int)g_renderer.dimensions.y;
    RenderTexture rt = LoadRenderTexture(w, h);
    if (!IsRenderTextureValid(rt)) return FALSE;
    BeginTextureMode(rt);
    DrawHelper(0, 0, w, -h, w, h);
    EndTextureMode();
    Image image = LoadImageFromTexture(rt.texture);
    BOOL ok = image.data != NULL;
    if (ok) {
        ImageFormat(&image, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
        memcpy(rgba, image.data, (size_t)w * (size_t)h * 4);
    }
    UnloadImage(image);
    UnloadRenderTexture(rt);
    return ok;
}

char* GPUModel() {
    return g_renderer.vulkan.core.general.gpuname;
}

void PollGPUCache(BOOL init) {
    if (init || (GetTime() - g_renderer.stats.cache.update_timer) > g_renderer.stats.cache.update_interval) {
		if (init) {
			ARRLIST_StaticString_add(&(g_renderer.vulkan.metadata.extensions.required), "VK_KHR_get_physical_device_properties2");
			if (!VUTIL_CheckGPUExtensionSupport(g_renderer.vulkan.core.general.gpu)) {
				g_renderer.stats.cache.available = FALSE;
			} else {
				g_renderer.stats.cache.available = TRUE;
			}
			ARRLIST_StaticString_remove(&(g_renderer.vulkan.metadata.extensions.required), g_renderer.vulkan.metadata.extensions.required.size - 1);
		}
		if (g_renderer.stats.cache.available) {
			g_renderer.stats.cache.update_timer = GetTime();
			g_renderer.stats.cache.heap_budget = (VkPhysicalDeviceMemoryBudgetPropertiesEXT) { 0 };
	        g_renderer.stats.cache.heap_budget.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
			g_renderer.stats.cache.heap_budget.pNext = NULL;
			g_renderer.stats.cache.heap_props = (VkPhysicalDeviceMemoryProperties2) { 0 };
			g_renderer.stats.cache.heap_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
			g_renderer.stats.cache.heap_props.pNext = &(g_renderer.stats.cache.heap_budget);
			vkGetPhysicalDeviceMemoryProperties2(g_renderer.vulkan.core.general.gpu, &(g_renderer.stats.cache.heap_props));
		}
    }
}

size_t GPUHeapCount() {
	if (!g_renderer.stats.cache.available) return 0;
    return g_renderer.stats.cache.heap_props.memoryProperties.memoryHeapCount;
}

size_t GPUHeapUsage(size_t i) {
	if (!g_renderer.stats.cache.available) return 0;
    return g_renderer.stats.cache.heap_budget.heapUsage[i];
}

size_t GPUHeapBudget(size_t i) {
	if (!g_renderer.stats.cache.available) return 0;
    return g_renderer.stats.cache.heap_budget.heapBudget[i];
}

const char* GPUHeapType(size_t i) {
	if (!g_renderer.stats.cache.available) return "Unavailable";
    if (g_renderer.stats.cache.heap_props.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
        return "LOCAL";
    if (g_renderer.stats.cache.heap_props.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_MULTI_INSTANCE_BIT)
        return "MULTI";
    return "SHARE";
}

void SubmitExternalShader(const char* location, const char* binary, size_t invocations) {
    EZ_ASSERT(!g_renderer_init, "Cannot submit external shaders after renderer has been initialized");
    ARRLIST_ShaderLocation_add(&(g_renderer.externals), (ShaderLocation){ location, binary, invocations });
}

ShaderBuffer* CreateExternalBuffer(const char* bindname, size_t size) {
    EZ_ASSERT(!g_renderer_init, "Cannot create external buffers after renderer has been initialized");
    ShaderBuffer sb = { 0 };
    sb.bindname = bindname;
    sb.size = size;
    if (size != 0) sb.data = EZ_ALLOC(size, sizeof(char));
    ARRLIST_ShaderBuffer_add(&(g_renderer.ebuffers), sb);
    return &(g_renderer.ebuffers.data[g_renderer.ebuffers.size - 1]);
}

void UpdateShaderBuffer(ShaderBuffer* buffer) {
    buffer->update = TRUE;
}

void ClearScene(BOOL hard) {
    ClearTriangles();
    ClearVertices();
    ClearNormals();
    ClearUVs();
    ClearMaterials();
    if (!hard) SubmitDefaultMaterial();
    UpdateMaterials();
    ClearLights();
    ClearMeshDescriptors();
    RigReleaseCaches();
    ClearAnimations();
    ClearSimulation();
    ClearSplats();
    SubsurfaceClear();
    ClearTextures();
    DeselectEditTarget();
    if (hard) ClearCameras();
}

RendererStats GetRenderStats() {
    return g_renderer.stats;
}

void ResetAccumulation() {
    g_renderer.stats.accumulation = 0;
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) g_renderer.stats.variance[i].samples = 0;
    RendererCamera()->config.reset = TRUE;
}

size_t RenderVarianceSamples() {
    size_t samples = (size_t)-1;
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++)
        if (g_renderer.stats.variance[i].samples < samples) samples = g_renderer.stats.variance[i].samples;
    return samples;
}

float RenderVariance() {
    if (RenderVarianceSamples() < 2) return INFINITY;
    float variance = 0.0f;
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) variance += g_renderer.stats.variance[i].variance;
    return variance / (float)CPUSWAP_LENGTH;
}

float RenderNoise() {
    if (RenderVarianceSamples() < 2) return INFINITY;
    float noise = 0.0f;
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) noise += g_renderer.stats.variance[i].noise;
    return noise / (float)CPUSWAP_LENGTH;
}

BOOL RenderConverged(float threshold) {
    return RenderVarianceSamples() >= RENDER_CONVERGED_MIN_SAMPLES && RenderNoise() <= threshold;
}
