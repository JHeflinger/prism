#include "renderer.h"
#include "renderer/vulkan/vresource.h"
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
#include "ui/panels/recording.h"
#include "ui/panels/edit.h"
#include <core/config.h>
#include <util/logger.h>
#include <GLFW/glfw3.h>
#include <time.h>

static Renderer g_renderer = { 0 };
static Vector2 g_override_resolution = { 0 };
static float g_rft = 0.0f;
static BOOL g_renderer_init = FALSE;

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

Renderer* RawRendererRef() {
    return &g_renderer;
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
    FindAndResizeImage("hdrImage", width, height);
    FindAndResizeImage("denoiseImageA", width, height);
    FindAndResizeImage("denoiseImageB", width, height);
    FindAndResizeImage("outputImage", width, height);
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        VUTIL_DestroyBuffer(g_renderer.vulkan.core.context.renderdata.ssbos[i]);
        UnloadRenderTexture(g_renderer.swapchain.target[i]);
    }
    VCLEAN_Bridge(g_renderer.vulkan.core.bridge);
    g_renderer.dimensions = (Vector2){ (float)width, (float)height };
    g_renderer.pixels = width * height;
    BOOL result =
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

    // destroy shaders
    UnregisterShaders();

    // destroy vulkan resources
    VCLEAN_Vulkan(&(g_renderer.vulkan));

    // unload cpu swap textures
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++)
	    UnloadRenderTexture(g_renderer.swapchain.target[i]);
}

void Render() {
    static BOOL async_update = TRUE;
	size_t new_ind = (g_renderer.swapchain.index + 1) % CPUSWAP_LENGTH;
    BOOL resized_buffers = FALSE;
    BOOL is_transferring = FALSE;
    BOOL is_pathtraciing = RendererCamera()->config.flags & PATHTRACE_SHADER_FLAG;

    // update calculated sizes
    g_renderer.geometry.maxprimitives = g_renderer.geometry.triangles.size + g_renderer.geometry.splats.size;
    g_renderer.geometry.mostprimitives = g_renderer.geometry.triangles.size > g_renderer.geometry.splats.size ? g_renderer.geometry.triangles.size : g_renderer.geometry.splats.size;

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
            } else { \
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
        //TRANSFER_UPDATE(simulation, sim_size, SimSize(g_renderer.geometry.fluid), SimSize(g_renderer.geometry.fluid), fluid, Simulation, FALSE); TODO: the sampler here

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
                if (!is_transferring) { is_transferring = TRUE; VUTIL_BeginTransferCommands(); }
                VUPDT_Emissives(&(g_renderer.vulkan.core.geometry.emissives));
                VUPDT_Aliases(&(g_renderer.vulkan.core.geometry.aliases));
            }
        }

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

        // dispatch transfer commands
        if (is_transferring) VUTIL_EndTransferCommands();

        // update all descriptor sets if needed
        if (resized_buffers) {
            VUPDT_DescriptorSetsAll(g_renderer.vulkan.core.context.renderdata.descriptors);
        }

        if (!is_transferring) { // TODO: remove the condition!
            // open resource updates
            OpenResourceUpdates();

            if (g_renderer.geometry.changes.update_normals) {
                g_renderer.geometry.changes.update_normals = FALSE;
                FindAndUpdateSingleSSBO(
                    "NormalSSBOIn",
                    g_renderer.geometry.normals.data,
                    g_renderer.geometry.normals.size * sizeof(vec4),
                    g_renderer.geometry.normals.maxsize * sizeof(vec4));
                FindAndResizeSingleSSBO("TransformedNormalSSBOIn", g_renderer.geometry.normals.maxsize * sizeof(vec4)); // TODO: tbh we can probably actually just SHOULD make this ignore resize if same maxsize durr 
            }

            if (g_renderer.geometry.changes.update_uvs) {
                g_renderer.geometry.changes.update_uvs = FALSE;
                FindAndUpdateSingleSSBO(
                    "UVSSBOIn",
                    g_renderer.geometry.uvs.data,
                    g_renderer.geometry.uvs.size * sizeof(vec2),
                    g_renderer.geometry.uvs.maxsize * sizeof(vec2));
            }

            if (g_renderer.geometry.changes.update_vertices) {
                g_renderer.geometry.changes.update_vertices = FALSE;
                FindAndUpdateSingleSSBO(
                    "VertexSSBOIn",
                    g_renderer.geometry.vertices.data,
                    g_renderer.geometry.vertices.size * sizeof(vec4),
                    g_renderer.geometry.vertices.maxsize * sizeof(vec4));
                FindAndResizeSingleSSBO("TransformedVertexSSBOIn", g_renderer.geometry.vertices.maxsize * sizeof(vec4));
            }

            if (g_renderer.geometry.changes.update_splats) {
                g_renderer.geometry.changes.update_splats = FALSE;
                FindAndUpdateSingleSSBO(
                    "SplatSourceSSBOIn",
                    g_renderer.geometry.splats.data,
                    g_renderer.geometry.splats.size * sizeof(GaussianSplat),
                    g_renderer.geometry.splats.maxsize * sizeof(GaussianSplat));
                FindAndResizeSingleSSBO("SplatSSBOIn", g_renderer.geometry.splats.maxsize * sizeof(GaussianSplat));
            }

            if (g_renderer.geometry.changes.update_materials) {
                g_renderer.geometry.changes.update_materials = FALSE;
                FindAndUpdateSingleSSBO(
                    "MaterialSSBOIn",
                    g_renderer.geometry.materials.data,
                    g_renderer.geometry.materials.size * sizeof(SurfaceMaterial),
                    g_renderer.geometry.materials.maxsize * sizeof(SurfaceMaterial));
            }

            if (g_renderer.geometry.changes.update_lights) {
                g_renderer.geometry.changes.update_lights = FALSE;
                FindAndUpdateSingleSSBO(
                    "LightSSBOIn",
                    g_renderer.geometry.lights.data,
                    g_renderer.geometry.lights.size * sizeof(SceneLight),
                    g_renderer.geometry.lights.maxsize * sizeof(SceneLight));
            }

            if (g_renderer.geometry.changes.update_skins) {
                g_renderer.geometry.changes.update_skins = FALSE;
                FindAndUpdateSingleSSBO(
                    "SkinSSBOIn",
                    g_renderer.geometry.skins.data,
                    g_renderer.geometry.skins.size * sizeof(VertexSkin),
                    g_renderer.geometry.skins.maxsize * sizeof(VertexSkin));
            }

            if (g_renderer.geometry.changes.update_poses) {
                g_renderer.geometry.changes.update_poses = FALSE;
                FindAndUpdateSingleSSBO(
                    "PoseSSBOIn",
                    g_renderer.geometry.poses.data,
                    g_renderer.geometry.poses.size * sizeof(mat4),
                    g_renderer.geometry.poses.maxsize * sizeof(mat4));
            }

            if (g_renderer.geometry.changes.update_meshes) { // TODO: there's gotta be an easier way to do this..., maybe bind relations to a resource?
                g_renderer.geometry.changes.update_meshes = FALSE;
                FindAndUpdateSingleSSBO(
                    "TransformsSSBOIn",
                    g_renderer.geometry.meshes.data,
                    g_renderer.geometry.meshes.size * sizeof(MeshDescriptor),
                    g_renderer.geometry.meshes.maxsize * sizeof(MeshDescriptor));
                UpdateTriangles(); // tmp
            }

            if (g_renderer.geometry.changes.update_triangles) {
                g_renderer.geometry.changes.update_triangles = FALSE;
                FindAndUpdateSingleSSBO(
                    "TriangleSSBOIn",
                    g_renderer.geometry.triangles.data,
                    g_renderer.geometry.triangles.size * sizeof(Triangle),
                    g_renderer.geometry.triangles.maxsize * sizeof(Triangle));
                // WARN: this is currently bound to whenever trianlges update at all, not just when they resize!!
                // original was if tri on resize
                size_t fullcount = RawRendererRef()->geometry.triangles.maxsize + RawRendererRef()->geometry.splats.maxsize;
                size_t maxcount = RawRendererRef()->geometry.triangles.maxsize > RawRendererRef()->geometry.splats.maxsize ? RawRendererRef()->geometry.triangles.maxsize : RawRendererRef()->geometry.splats.maxsize;
                size_t groups = (size_t)ceil(maxcount / (float)INVOCATION_GROUP_SIZE);
                FindAndResizeSingleSSBO("WorkGroupHistorySSBOIn", 16 * sizeof(uint32_t) * groups);
                FindAndResizeSingleSSBO("WorkGroupOffsetSSBOIn", 16 * sizeof(uint32_t) * groups);
                FindAndResizeSingleSSBO("MortonSSBOIn", sizeof(uint32_t) * maxcount);
                FindAndResizeSingleSSBO("IndexSSBOIn", sizeof(uint32_t) * maxcount);
                FindAndResizeSingleSSBO("MortonSwapSSBOIn", sizeof(uint32_t) * maxcount);
                FindAndResizeSingleSSBO("IndexSwapSSBOIn", sizeof(uint32_t) * maxcount);
                FindAndResizeSingleSSBO("BoundingBoxSSBOIn", sizeof(AxisAlignedBoundingBox) * maxcount);
                FindAndResizeSingleSSBO("BVHNodeSSBOIn", sizeof(BVHNode) * fullcount * 2);
                FindAndResizeSingleSSBO("FlatBVHNodeSSBOIn", sizeof(FlatBVHNode) * fullcount * 2);
                FindAndResizeSingleSSBO("BucketBaseSSBOIn", sizeof(uint32_t) * 16); // TODO: this is redundant actually, remove this and initialize it properly and just never have to update it
                FindAndResizeSingleSSBO("TriangleMeshSSBOIn", sizeof(uint32_t) * maxcount);
            } // TODO: fuck ok now we gotta figure out the bvh shit
            // so to do thiis, we need to 1. implement transient ssbos and 2. add links/binds
            // you should be able to basically bind an update flag, src data, fill, and capacity (which are unions of either a value or a func)
            // thus for bvh we can bind the transient to the triangles update | splat update, as well as the triangle/splat maxsize.
            // and emission alias too, we need to be able to differentiate between a hard update, so make sure the bvh resize is bound to the onresize condition of trianlges too

            // close resource updates
            CloseResourceUpdates();
        }

        // update uniform buffers
        {
        	// relative mouse coords
            Rectangle viewport_rec = GetViewportRec();
            Vector2 renderer_dimensions = g_renderer.dimensions;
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
            if (cam_reset) g_renderer.stats.accumulation = 0;

            // exact sample count of the image this frame accumulates into, which the variance estimate depends on
            VarianceStats* vstats = g_renderer.stats.variance;
            size_t frame = g_renderer.swapchain.index;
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
                ubo.width = g_renderer.dimensions.x;
                ubo.height = g_renderer.dimensions.y;
                ubo.triangles = g_renderer.geometry.triangles.size;
                ubo.splats = g_renderer.geometry.splats.size;
                ubo.viewport[0] = RequestingIgnoreScissor() ? ubo.width : g_renderer.viewport.x;
                ubo.viewport[1] = RequestingIgnoreScissor() ? ubo.height : g_renderer.viewport.y;
                ubo.emissives = g_renderer.geometry.emissives.size;
                ubo.frametime = RenderFrameTime();
                ubo.seed = rand();
                ubo.lights = g_renderer.geometry.lights.size;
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
                ubo.meshes = (uint32_t)g_renderer.geometry.meshes.size;
                FindAndWriteUniformBuffer("UniformBufferObject", &ubo, g_renderer.swapchain.index);
            }

            // overlay uniform buffer
            {
                OverlayUniformBufferObject ubo = { 0 };
                ubo.mouse_x = mx;
                ubo.mouse_y = my;
        		ubo.image_width = g_renderer.dimensions.x;
        		ubo.image_height = g_renderer.dimensions.y;
                ubo.single_selected_tid = GetSelectedTriangle();
                ubo.single_selected_vid = GetSelectedVertex();
                ubo.divisor = RendererCamera()->config.flags & PATHTRACE_SHADER_FLAG ? CPUSWAP_LENGTH : 1;
                ubo.mode = GetOverlayMode();
                ubo.wireframe = (uint32_t)RendererCamera()->config.wireframe;
                ubo.light_base = (uint32_t)(g_renderer.geometry.triangles.size + g_renderer.geometry.splats.size);
                ubo.light_count = (uint32_t)g_renderer.geometry.lights.size;
                ubo.single_selected_lid = GetSelectedLight() < g_renderer.geometry.lights.size ? GetSelectedLight() : (uint32_t)-1;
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
                FindAndWriteUniformBuffer("OverlayUniformBufferObject", &ubo, g_renderer.swapchain.index);
            }

            // geometry uniform buffer
            {
                GeometryUniformBufferObject ubo = { 0 };
                glm_vec3_copy(g_renderer.geometry.bounds.min, ubo.minBB);
                glm_vec3_copy(g_renderer.geometry.bounds.max, ubo.maxBB);
                FindAndWriteUniformBuffer("GeometryUniformBufferObject", &ubo, g_renderer.swapchain.index);
            }

            // simulation uniform buffer
            {
                SimulationUniformBufferObject ubo = { 0 };
                ubo.minBB[0] = -(float)(g_renderer.geometry.fluid.width) * 0.5f;
                ubo.minBB[1] = -(float)(g_renderer.geometry.fluid.height) * 0.5f;
                ubo.minBB[2] = -(float)(g_renderer.geometry.fluid.length) * 0.5f;
                ubo.maxBB[0] = (float)(g_renderer.geometry.fluid.width) * 0.5f;
                ubo.maxBB[1] = (float)(g_renderer.geometry.fluid.height) * 0.5f;
                ubo.maxBB[2] = (float)(g_renderer.geometry.fluid.length) * 0.5f;
                ubo.style = g_renderer.geometry.fluid.style;
                FindAndWriteUniformBuffer("SimulationUniformBufferObject", &ubo, g_renderer.swapchain.index);
            }
        }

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
