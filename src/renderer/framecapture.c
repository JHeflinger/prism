#include "framecapture.h"
#include "renderer/vulkan/vresource.h"
#include "renderer/vulkan/vshaders.h"
#include "renderer/primitive.h"
#include "renderer/renderer.h"
#include "renderer/texture.h"
#include "renderer/splat.h"
#include "renderer/light.h"
#include "renderer/mesh.h"
#include <util/logger.h>
#include <easymemory.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <time.h>

IMPL_ARRLIST(SnapshotField);
IMPL_ARRLIST(SnapshotResource);
IMPL_ARRLIST(SnapshotShader);
IMPL_ARRLIST(SnapshotPass);
IMPL_ARRLIST(SnapshotFrame);

#define TIMESTAMPS_PER_SLOT (2 + 2 * SNAPSHOT_MAX_PASSES)
#define SNAPSHOT_FORMAT "prism-snapshot"
#define SNAPSHOT_VERSION 2

typedef struct {
    BOOL timestamps;
    BOOL invocations;
    BOOL executables;
    uint32_t family;
    uint32_t valid_bits;
    uint64_t mask;
    double period_ns;
    char reason[256];
    VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR executable_features;
    PFN_vkGetPipelineExecutablePropertiesKHR get_executables;
    PFN_vkGetPipelineExecutableStatisticsKHR get_statistics;
} CaptureCaps;

typedef struct {
    BOOL active;
    SnapshotFrame frame;
    uint32_t timestamps;
    uint32_t end_of_frame;
    uint32_t start_query[SNAPSHOT_MAX_PASSES];
    uint32_t end_query[SNAPSHOT_MAX_PASSES];
} PendingFrame;

static CaptureCaps g_caps = { 0 };
static VkQueryPool g_timestamp_pool = VK_NULL_HANDLE;
static VkQueryPool g_statistics_pool = VK_NULL_HANDLE;
static PendingFrame g_pending[CPUSWAP_LENGTH] = { 0 };
static BOOL g_recording = FALSE;
static size_t g_record_slot = 0;
static double g_record_start = 0.0;
static uint32_t g_batch_start_query = 0;
static BOOL g_statistics_open = FALSE;
static uint64_t g_frame_counter = 0;
static BOOL g_clock_valid = FALSE;
static uint64_t g_clock_base = 0;
static double g_previous_end_ms = 0.0;
static Snapshot g_snapshot = { 0 };
static BOOL g_has_snapshot = FALSE;
static BOOL g_capturing = FALSE;
static BOOL g_serialize = FALSE;
static uint32_t g_requested = 0;
static uint32_t g_recorded = 0;
static uint32_t g_collected = 0;

static VkDevice Device() {
    return RawRendererRef()->vulkan.core.general.interface;
}

static void Field(ARRLIST_SnapshotField* list, const char* key, const char* fmt, ...) {
    SnapshotField f = { 0 };
    snprintf(f.key, sizeof(f.key), "%s", key);
    va_list args;
    va_start(args, fmt);
    vsnprintf(f.value, sizeof(f.value), fmt, args);
    va_end(args);
    ARRLIST_SnapshotField_add(list, f);
}

static void FreeShader(SnapshotShader* shader) {
    ARRLIST_SnapshotResource_clear(&(shader->resources));
    ARRLIST_SnapshotField_clear(&(shader->stats));
}

static void FreeSnapshot(Snapshot* s) {
    for (size_t i = 0; i < s->shaders.size; i++) FreeShader(&(s->shaders.data[i]));
    for (size_t i = 0; i < s->frames.size; i++) ARRLIST_SnapshotPass_clear(&(s->frames.data[i].passes));
    ARRLIST_SnapshotShader_clear(&(s->shaders));
    ARRLIST_SnapshotFrame_clear(&(s->frames));
    ARRLIST_SnapshotField_clear(&(s->device));
    ARRLIST_SnapshotField_clear(&(s->settings));
    *s = (Snapshot){ 0 };
}

static const char* VendorName(uint32_t vendor) {
    switch (vendor) {
        case 0x10DE: return "NVIDIA";
        case 0x8086: return "Intel";
        case 0x1002: return "AMD";
        case 0x13B5: return "ARM";
        case 0x5143: return "Qualcomm";
        case 0x106B: return "Apple";
        case 0x10005: return "Mesa";
        default: return "unknown";
    }
}

static const char* DeviceTypeName(VkPhysicalDeviceType type) {
    switch (type) {
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return "discrete";
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return "virtual";
        case VK_PHYSICAL_DEVICE_TYPE_CPU: return "cpu";
        default: return "other";
    }
}

static void DescribeDevice(ARRLIST_SnapshotField* out) {
    VkPhysicalDevice gpu = RawRendererRef()->vulkan.core.general.gpu;
    VkPhysicalDeviceDriverProperties driver = { 0 };
    driver.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
    VkPhysicalDeviceProperties2 props = { 0 };
    props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    VkPhysicalDeviceProperties basic;
    vkGetPhysicalDeviceProperties(gpu, &basic);
    if (basic.apiVersion >= VK_API_VERSION_1_2) props.pNext = &driver;
    vkGetPhysicalDeviceProperties2(gpu, &props);
    VkPhysicalDeviceProperties* p = &(props.properties);
    time_t now = time(NULL);
    char when[64] = { 0 };
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", localtime(&now));
    Field(out, "Captured", "%s", when);
    Field(out, "Device", "%s", p->deviceName);
    Field(out, "Vendor", "%s (0x%04X)", VendorName(p->vendorID), p->vendorID);
    Field(out, "Device ID", "0x%04X", p->deviceID);
    Field(out, "Device type", "%s", DeviceTypeName(p->deviceType));
    if (driver.driverName[0] != '\0') Field(out, "Driver", "%s %s", driver.driverName, driver.driverInfo);
    Field(out, "Driver version", "0x%08X", p->driverVersion);
    Field(out, "Vulkan", "%u.%u.%u", VK_API_VERSION_MAJOR(p->apiVersion), VK_API_VERSION_MINOR(p->apiVersion), VK_API_VERSION_PATCH(p->apiVersion));
    Field(out, "Timestamp period", "%.4f ns", g_caps.period_ns);
    Field(out, "Timestamp bits", "%u", g_caps.valid_bits);
    Field(out, "Invocation counts", "%s", g_caps.invocations ? "yes" : "unavailable");
    Field(out, "Shader statistics", "%s", g_caps.executables ? "yes" : "unavailable");
    Field(out, "Max workgroups (x)", "%u", p->limits.maxComputeWorkGroupCount[0]);
    Field(out, "Workgroup size", "%u", INVOCATION_GROUP_SIZE);
}

static void DescribeSettings(ARRLIST_SnapshotField* out) {
    RendererConfig* c = RenderConfig();
    Field(out, "Pipeline", "%s", (c->flags & PATHTRACE_SHADER_FLAG) ? "path trace" : "preview");
    Field(out, "Resolution", "%dx%d", (int)RawRendererRef()->dimensions.x, (int)RawRendererRef()->dimensions.y);
    Field(out, "Samples per frame", "%zu", c->multiplier);
    Field(out, "Max bounces", "%zu", c->maxbounces);
    Field(out, "Max SSS bounces", "%zu", c->maxsssbounces);
    Field(out, "Async", "%s", c->async ? "on" : "off");
    Field(out, "Direct lighting", "%s%s", c->direct ? "on" : "off", c->directonly ? " (only)" : "");
    Field(out, "Scene lighting", "%s%s", c->scenelighting ? "on" : "off", c->scenelightingonly ? " (only)" : "");
    Field(out, "Scene light shadows", "%s", c->scenelightshadows ? "on" : "off");
    Field(out, "Splat shadows", "%s", c->splatshadows ? "on" : "off");
    Field(out, "Splat occlusion", "%s", c->splatocclusion ? "on" : "off");
    Field(out, "Subsurface (gsss)", "%s", c->gsssenabled ? "on" : "off");
    Field(out, "Exit SSS", "%s", c->exitsss ? "on" : "off");
    Field(out, "Spectral", "%s", c->spectral ? "on" : "off");
    Field(out, "Screenspace", "%s", c->screenspace ? "on" : "off");
    if (c->denoise) Field(out, "Denoise", "on (%zu iterations)", c->denoiseiterations);
    else Field(out, "Denoise", "off");
    Field(out, "Debug mode", "%d", (int)c->debug);
    Field(out, "Whitepoint", "%.3f", c->whitepoint);
    Field(out, "Gamma", "%.3f", c->gamma);
    Field(out, "Pipeline flags", "0x%08X", (unsigned)c->flags);
}

static void ShaderDisplayName(const char* filename, char* out, size_t size) {
    const char* base = strrchr(filename, '/');
    const char* back = strrchr(filename, '\\');
    if (back && (!base || back > base)) base = back;
    base = base ? base + 1 : filename;
    snprintf(out, size, "%s", base);
    char* dot = strstr(out, ".comp");
    if (dot) *dot = '\0';
}

static void DescribeExecutables(VkPipeline pipeline, ARRLIST_SnapshotField* out) {
    if (!g_caps.executables || pipeline == VK_NULL_HANDLE) return;
    VkPipelineInfoKHR pinfo = { 0 };
    pinfo.sType = VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR;
    pinfo.pipeline = pipeline;
    uint32_t nexec = 0;
    if (g_caps.get_executables(Device(), &pinfo, &nexec, NULL) != VK_SUCCESS || nexec == 0) return;
    if (nexec > 4) nexec = 4;
    VkPipelineExecutablePropertiesKHR props[4];
    for (uint32_t e = 0; e < nexec; e++) {
        props[e] = (VkPipelineExecutablePropertiesKHR){ 0 };
        props[e].sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR;
    }
    if (g_caps.get_executables(Device(), &pinfo, &nexec, props) < 0) return;
    for (uint32_t e = 0; e < nexec; e++) {
        char prefix[16] = { 0 };
        if (nexec > 1) snprintf(prefix, sizeof(prefix), "[%u] ", e);
        char key[SNAPSHOT_KEY];
        snprintf(key, sizeof(key), "%sExecutable", prefix);
        Field(out, key, "%s, subgroup %u", props[e].name, props[e].subgroupSize);
        VkPipelineExecutableInfoKHR einfo = { 0 };
        einfo.sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR;
        einfo.pipeline = pipeline;
        einfo.executableIndex = e;
        uint32_t nstat = 0;
        if (g_caps.get_statistics(Device(), &einfo, &nstat, NULL) != VK_SUCCESS || nstat == 0) continue;
        VkPipelineExecutableStatisticKHR* stats = EZ_ALLOC(nstat, sizeof(VkPipelineExecutableStatisticKHR));
        for (uint32_t s = 0; s < nstat; s++) stats[s].sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR;
        if (g_caps.get_statistics(Device(), &einfo, &nstat, stats) >= 0) {
            for (uint32_t s = 0; s < nstat; s++) {
                snprintf(key, sizeof(key), "%s%.*s", prefix, (int)(sizeof(key) - 1 - strlen(prefix)), stats[s].name);
                switch (stats[s].format) {
                    case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR:
                        Field(out, key, "%s", stats[s].value.b32 ? "true" : "false"); break;
                    case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR:
                        Field(out, key, "%lld", (long long)stats[s].value.i64); break;
                    case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR:
                        Field(out, key, "%llu", (unsigned long long)stats[s].value.u64); break;
                    case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_FLOAT64_KHR:
                        Field(out, key, "%.4g", stats[s].value.f64); break;
                    default: break;
                }
            }
        }
        EZ_FREE(stats);
    }
}

static uint32_t SessionShader(size_t handle) {
    VulkanShader* shader = ShaderRef(handle);
    char name[SNAPSHOT_KEY];
    ShaderDisplayName(shader->filename, name, sizeof(name));
    for (size_t i = 0; i < g_snapshot.shaders.size; i++)
        if (strcmp(g_snapshot.shaders.data[i].name, name) == 0) return (uint32_t)i;
    SnapshotShader s = { 0 };
    snprintf(s.name, sizeof(s.name), "%s", name);
    for (size_t v = 0; v < shader->variables[0].size; v++) {
        VulkanBoundVariable* var = &(shader->variables[0].data[v]);
        SnapshotResource r = { 0 };
        snprintf(r.name, sizeof(r.name), "%s", var->name);
        r.type = var->type;
        r.access = var->usage;
        r.bytes = ResourceBytes(var->handle);
        ARRLIST_SnapshotResource_add(&(s.resources), r);
    }
    DescribeExecutables(shader->pipe.pipeline, &(s.stats));
    ARRLIST_SnapshotShader_add(&(g_snapshot.shaders), s);
    return (uint32_t)(g_snapshot.shaders.size - 1);
}

void* FrameCapturePrepareDevice(VkPhysicalDevice gpu, uint32_t queue_family, VkPhysicalDeviceFeatures* features, ARRLIST_StaticString* extensions) {
    g_caps = (CaptureCaps){ 0 };
    g_caps.family = queue_family;
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    uint32_t nfamilies = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &nfamilies, NULL);
    VkQueueFamilyProperties* families = EZ_ALLOC(nfamilies ? nfamilies : 1, sizeof(VkQueueFamilyProperties));
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &nfamilies, families);
    g_caps.valid_bits = queue_family < nfamilies ? families[queue_family].timestampValidBits : 0;
    EZ_FREE(families);
    g_caps.period_ns = props.limits.timestampPeriod;
    if (g_caps.valid_bits == 0) {
        snprintf(g_caps.reason, sizeof(g_caps.reason), "The render queue (family %u) does not support timestamp queries", queue_family);
    } else if (!(g_caps.period_ns > 0.0)) {
        snprintf(g_caps.reason, sizeof(g_caps.reason), "The device reports no timestamp period");
    } else {
        g_caps.timestamps = TRUE;
        g_caps.mask = g_caps.valid_bits >= 64 ? ~0ull : ((1ull << g_caps.valid_bits) - 1ull);
    }
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(gpu, &supported);
    if (g_caps.timestamps && supported.pipelineStatisticsQuery) {
        features->pipelineStatisticsQuery = VK_TRUE;
        g_caps.invocations = TRUE;
    }
    uint32_t nexts = 0;
    vkEnumerateDeviceExtensionProperties(gpu, NULL, &nexts, NULL);
    VkExtensionProperties* exts = EZ_ALLOC(nexts ? nexts : 1, sizeof(VkExtensionProperties));
    vkEnumerateDeviceExtensionProperties(gpu, NULL, &nexts, exts);
    BOOL has_executables = FALSE;
    for (uint32_t i = 0; i < nexts; i++)
        if (strcmp(exts[i].extensionName, VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME) == 0) has_executables = TRUE;
    EZ_FREE(exts);
    if (has_executables) {
        VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR query = { 0 };
        query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR;
        VkPhysicalDeviceFeatures2 f2 = { 0 };
        f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        f2.pNext = &query;
        vkGetPhysicalDeviceFeatures2(gpu, &f2);
        if (query.pipelineExecutableInfo) {
            ARRLIST_StaticString_add(extensions, VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME);
            g_caps.executable_features = (VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR){ 0 };
            g_caps.executable_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR;
            g_caps.executable_features.pipelineExecutableInfo = VK_TRUE;
            g_caps.executables = TRUE;
            return &(g_caps.executable_features);
        }
    }
    return NULL;
}

void FrameCaptureInitialize() {
    if (g_caps.executables) {
        g_caps.get_executables = (PFN_vkGetPipelineExecutablePropertiesKHR)vkGetDeviceProcAddr(Device(), "vkGetPipelineExecutablePropertiesKHR");
        g_caps.get_statistics = (PFN_vkGetPipelineExecutableStatisticsKHR)vkGetDeviceProcAddr(Device(), "vkGetPipelineExecutableStatisticsKHR");
        if (!g_caps.get_executables || !g_caps.get_statistics) g_caps.executables = FALSE;
    }
    if (!g_caps.timestamps) {
        logwarn("Frame capture unavailable: %s", g_caps.reason);
        return;
    }
    VkQueryPoolCreateInfo info = { 0 };
    info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = CPUSWAP_LENGTH * TIMESTAMPS_PER_SLOT;
    if (vkCreateQueryPool(Device(), &info, NULL, &g_timestamp_pool) != VK_SUCCESS) {
        g_caps.timestamps = FALSE;
        snprintf(g_caps.reason, sizeof(g_caps.reason), "Unable to create a timestamp query pool");
        logwarn("Frame capture unavailable: %s", g_caps.reason);
        return;
    }
    if (g_caps.invocations) {
        VkQueryPoolCreateInfo sinfo = { 0 };
        sinfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        sinfo.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS;
        sinfo.queryCount = CPUSWAP_LENGTH * SNAPSHOT_MAX_PASSES;
        sinfo.pipelineStatistics = VK_QUERY_PIPELINE_STATISTIC_COMPUTE_SHADER_INVOCATIONS_BIT;
        if (vkCreateQueryPool(Device(), &sinfo, NULL, &g_statistics_pool) != VK_SUCCESS) g_caps.invocations = FALSE;
    }
}

VkPipelineCreateFlags FrameCapturePipelineFlags() {
    return g_caps.executables ? VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR : 0;
}

void FrameCaptureShutdown() {
    if (g_timestamp_pool != VK_NULL_HANDLE) vkDestroyQueryPool(Device(), g_timestamp_pool, NULL);
    if (g_statistics_pool != VK_NULL_HANDLE) vkDestroyQueryPool(Device(), g_statistics_pool, NULL);
    g_timestamp_pool = VK_NULL_HANDLE;
    g_statistics_pool = VK_NULL_HANDLE;
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        ARRLIST_SnapshotPass_clear(&(g_pending[i].frame.passes));
        g_pending[i] = (PendingFrame){ 0 };
    }
    FreeSnapshot(&g_snapshot);
    g_has_snapshot = FALSE;
    g_capturing = FALSE;
}

void FrameCaptureRecordBegin(VkCommandBuffer command, RenderGraph* graph, BOOL recompiled) {
    g_frame_counter++;
    g_recording = FALSE;
    if (!g_capturing || g_recorded >= g_requested || g_timestamp_pool == VK_NULL_HANDLE) return;
    size_t slot = RawRendererRef()->swapchain.index;
    if (g_pending[slot].active) FrameCaptureResolve(slot); // its fence has signalled before the slot is recorded again

    PendingFrame* p = &(g_pending[slot]);
    ARRLIST_SnapshotPass_clear(&(p->frame.passes));
    *p = (PendingFrame){ 0 };
    SnapshotFrame* f = &(p->frame);
    Renderer* r = RawRendererRef();
    f->frame = g_frame_counter;
    f->cpu_frame_ms = 1000.0 * GetFrameTime();
    f->batches = (uint32_t)graph->batches.size;
    f->recompiled = recompiled ? 1 : 0;
    f->pathtracing = (RenderConfig()->flags & PATHTRACE_SHADER_FLAG) ? 1 : 0;
    f->width = (uint32_t)r->dimensions.x;
    f->height = (uint32_t)r->dimensions.y;
    f->accumulation = (uint64_t)r->stats.accumulation;
    f->triangles = NumTriangles();
    f->vertices = NumVertices();
    f->splats = NumSplats();
    f->meshes = NumMeshes();
    f->lights = NumLights();
    f->emissives = NumEmissives();
    f->textures = NumTextures();
    f->cpu_memory = EZ_ALLOCATED();
    PollGPUCache(FALSE);
    for (size_t h = 0; h < GPUHeapCount(); h++) f->gpu_memory += GPUHeapUsage(h);

    uint32_t base = (uint32_t)(slot * TIMESTAMPS_PER_SLOT);
    vkCmdResetQueryPool(command, g_timestamp_pool, base, TIMESTAMPS_PER_SLOT);
    if (g_statistics_pool != VK_NULL_HANDLE)
        vkCmdResetQueryPool(command, g_statistics_pool, (uint32_t)(slot * SNAPSHOT_MAX_PASSES), SNAPSHOT_MAX_PASSES);
    vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_timestamp_pool, base);
    p->timestamps = 1;
    g_record_slot = slot;
    g_record_start = GetTime();
    g_statistics_open = FALSE;
    g_recording = TRUE;
}

BOOL FrameCaptureSerializing() {
    return g_recording && g_serialize;
}

void FrameCaptureRecordPassBegin(VkCommandBuffer command, size_t batch, size_t index, ShaderPass* pass) {
    if (!g_recording) return;
    PendingFrame* p = &(g_pending[g_record_slot]);
    SnapshotPass sp = { 0 };
    sp.shader = SessionShader(pass->handle);
    sp.batch = (uint32_t)batch;
    sp.index = (uint32_t)index;
    sp.order = (uint32_t)p->frame.passes.size;
    sp.threads = pass->details.threads;
    sp.groups = (pass->details.threads + INVOCATION_GROUP_SIZE - 1) / INVOCATION_GROUP_SIZE;
    sp.push = pass->details.push ? 1 : 0;
    memcpy(sp.constants, &(pass->details.constants), sizeof(sp.constants) < sizeof(pass->details.constants) ? sizeof(sp.constants) : sizeof(pass->details.constants));
    sp.timed = sp.order < SNAPSHOT_MAX_PASSES;
    if (strcmp(g_snapshot.shaders.data[sp.shader].name, "centroids") == 0) p->frame.bvh_rebuild = 1;
    if (sp.timed) {
        uint32_t base = (uint32_t)(g_record_slot * TIMESTAMPS_PER_SLOT);
        if (index == 0 || g_serialize) {
            g_batch_start_query = base + p->timestamps++;
            vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_timestamp_pool, g_batch_start_query);
        }
        p->start_query[sp.order] = g_batch_start_query;
        if (g_statistics_pool != VK_NULL_HANDLE) {
            vkCmdBeginQuery(command, g_statistics_pool, (uint32_t)(g_record_slot * SNAPSHOT_MAX_PASSES + sp.order), 0);
            g_statistics_open = TRUE;
        }
    }
    ARRLIST_SnapshotPass_add(&(p->frame.passes), sp);
}

void FrameCaptureRecordPassEnd(VkCommandBuffer command) {
    if (!g_recording) return;
    PendingFrame* p = &(g_pending[g_record_slot]);
    if (p->frame.passes.size == 0) return;
    SnapshotPass* sp = &(p->frame.passes.data[p->frame.passes.size - 1]);
    if (!sp->timed) return;
    if (g_statistics_open) {
        vkCmdEndQuery(command, g_statistics_pool, (uint32_t)(g_record_slot * SNAPSHOT_MAX_PASSES + sp->order));
        g_statistics_open = FALSE;
    }
    uint32_t q = (uint32_t)(g_record_slot * TIMESTAMPS_PER_SLOT) + p->timestamps++;
    vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_timestamp_pool, q);
    p->end_query[sp->order] = q;
}

void FrameCaptureRecordEnd(VkCommandBuffer command) {
    if (!g_recording) return;
    PendingFrame* p = &(g_pending[g_record_slot]);
    p->end_of_frame = (uint32_t)(g_record_slot * TIMESTAMPS_PER_SLOT) + p->timestamps++;
    vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_timestamp_pool, p->end_of_frame);
    g_pending[g_record_slot].frame.cpu_record_ms = 1000.0 * (GetTime() - g_record_start);
    g_pending[g_record_slot].active = TRUE;
    g_recorded++;
    g_recording = FALSE;
}

void FrameCaptureResolve(size_t slot) {
    if (slot >= CPUSWAP_LENGTH || !g_pending[slot].active) return;
    PendingFrame* p = &(g_pending[slot]);
    p->active = FALSE;
    uint32_t base = (uint32_t)(slot * TIMESTAMPS_PER_SLOT);
    uint64_t* ticks = EZ_ALLOC(p->timestamps, sizeof(uint64_t));
    VkResult result = vkGetQueryPoolResults(
        Device(), g_timestamp_pool, base, p->timestamps,
        p->timestamps * sizeof(uint64_t), ticks, sizeof(uint64_t),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
    if (result == VK_SUCCESS) {
        double maxend = 0.0;
        uint32_t timed = 0;
        for (size_t i = 0; i < p->frame.passes.size; i++) {
            SnapshotPass* sp = &(p->frame.passes.data[i]);
            if (!sp->timed) continue;
            timed++;
            uint64_t s = (ticks[p->start_query[i] - base] - ticks[0]) & g_caps.mask;
            uint64_t e = (ticks[p->end_query[i] - base] - ticks[0]) & g_caps.mask;
            sp->start_ms = (double)s * g_caps.period_ns * 1e-6;
            sp->end_ms = (double)e * g_caps.period_ns * 1e-6;
            if (sp->end_ms < sp->start_ms) sp->end_ms = sp->start_ms;
            if (sp->end_ms > maxend) maxend = sp->end_ms;
        }
        p->frame.gpu_ms = maxend;
        double reached = 0.0;
        BOOL first = TRUE;
        for (size_t i = 0; i < p->frame.passes.size; i++) {
            SnapshotPass* sp = &(p->frame.passes.data[i]);
            if (!sp->timed) continue;
            BOOL segment = first || p->start_query[i] != p->start_query[i - 1];
            if (segment) {
                double gap = sp->start_ms > reached ? sp->start_ms - reached : 0.0;
                if (first) {
                    p->frame.acquire_ms = gap;
                } else {
                    sp->barrier_before_ms = gap;
                    p->frame.barrier_ms += gap;
                    p->frame.barriers++;
                }
                first = FALSE;
            }
            if (sp->end_ms > reached) reached = sp->end_ms;
        }
        double total = maxend;
        if (p->end_of_frame > base) {
            uint64_t e = (ticks[p->end_of_frame - base] - ticks[0]) & g_caps.mask;
            total = (double)e * g_caps.period_ns * 1e-6;
            if (total < maxend) total = maxend;
        }
        p->frame.total_ms = total;
        p->frame.readback_ms = total - maxend;
        if (!g_clock_valid) {
            g_clock_base = ticks[0];
            g_clock_valid = TRUE;
            p->frame.idle_before_ms = -1.0;
        } else {
            p->frame.gpu_start_ms = (double)((ticks[0] - g_clock_base) & g_caps.mask) * g_caps.period_ns * 1e-6;
            double idle = p->frame.gpu_start_ms - g_previous_end_ms;
            p->frame.idle_before_ms = idle > 0.0 ? idle : 0.0;
        }
        g_previous_end_ms = p->frame.gpu_start_ms + total;
        if (g_statistics_pool != VK_NULL_HANDLE && timed > 0) {
            uint64_t* counts = EZ_ALLOC(timed, sizeof(uint64_t));
            if (vkGetQueryPoolResults(
                    Device(), g_statistics_pool, (uint32_t)(slot * SNAPSHOT_MAX_PASSES), timed,
                    timed * sizeof(uint64_t), counts, sizeof(uint64_t),
                    VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS) {
                for (size_t i = 0; i < p->frame.passes.size && i < timed; i++) {
                    p->frame.passes.data[i].has_invocations = 1;
                    p->frame.passes.data[i].invocations = counts[i];
                }
            }
            EZ_FREE(counts);
        }
        ARRLIST_SnapshotFrame_add(&(g_snapshot.frames), p->frame);
        p->frame = (SnapshotFrame){ 0 };
    } else {
        logwarn("Frame capture: unable to read timestamps for a frame (%d), skipping it", (int)result);
        ARRLIST_SnapshotPass_clear(&(p->frame.passes));
        p->frame = (SnapshotFrame){ 0 };
    }
    EZ_FREE(ticks);
    g_collected++;
    if (g_collected >= g_requested) {
        g_capturing = FALSE;
        loginfo("Frame capture finished: %u frames", (unsigned)g_snapshot.frames.size);
    }
}

BOOL FrameCaptureSupported() {
    return g_caps.timestamps && g_timestamp_pool != VK_NULL_HANDLE;
}

const char* FrameCaptureUnsupportedReason() {
    return g_caps.reason[0] ? g_caps.reason : "Frame capture has not been initialized";
}

BOOL FrameCaptureInvocationsSupported() {
    return g_caps.invocations && g_statistics_pool != VK_NULL_HANDLE;
}

BOOL FrameCaptureShaderStatsSupported() {
    return g_caps.executables;
}

void FrameCaptureStart(uint32_t frames, BOOL serialize) {
    if (!FrameCaptureSupported() || g_capturing) return;
    if (frames == 0) frames = 1;
    if (frames > SNAPSHOT_MAX_FRAMES) frames = SNAPSHOT_MAX_FRAMES;
    FreeSnapshot(&g_snapshot);
    snprintf(g_snapshot.source, sizeof(g_snapshot.source), "live capture");
    g_snapshot.serialized = serialize;
    DescribeDevice(&(g_snapshot.device));
    DescribeSettings(&(g_snapshot.settings));
    g_has_snapshot = TRUE;
    g_serialize = serialize;
    g_requested = frames;
    g_recorded = 0;
    g_collected = 0;
    g_clock_valid = FALSE;
    g_previous_end_ms = 0.0;
    g_capturing = TRUE;
}

void FrameCaptureCancel() {
    if (!g_capturing) return;
    g_requested = g_recorded;
    if (g_collected >= g_requested) g_capturing = FALSE;
}

BOOL FrameCaptureActive() {
    return g_capturing;
}

uint32_t FrameCaptureRequested() {
    return g_requested;
}

uint32_t FrameCaptureCollected() {
    return g_collected;
}

Snapshot* FrameCaptureCurrent() {
    return g_has_snapshot ? &g_snapshot : NULL;
}

void FrameCaptureClear() {
    if (g_capturing) return;
    FreeSnapshot(&g_snapshot);
    g_has_snapshot = FALSE;
}

static void WriteString(FILE* f, const char* s) {
    fputc('"', f);
    for (const unsigned char* c = (const unsigned char*)s; *c; c++) {
        switch (*c) {
            case '"': fputs("\\\"", f); break;
            case '\\': fputs("\\\\", f); break;
            case '\n': fputs("\\n", f); break;
            case '\r': fputs("\\r", f); break;
            case '\t': fputs("\\t", f); break;
            default:
                if (*c < 0x20) fprintf(f, "\\u%04x", *c);
                else fputc(*c, f);
        }
    }
    fputc('"', f);
}

static void WriteFields(FILE* f, const char* name, ARRLIST_SnapshotField* fields, const char* indent) {
    fprintf(f, "%s\"%s\": {", indent, name);
    for (size_t i = 0; i < fields->size; i++) {
        fprintf(f, "%s\n%s  ", i ? "," : "", indent);
        WriteString(f, fields->data[i].key);
        fputs(": ", f);
        WriteString(f, fields->data[i].value);
    }
    if (fields->size) fprintf(f, "\n%s", indent);
    fputc('}', f);
}

BOOL FrameCaptureExport(const char* path) {
    if (!g_has_snapshot || g_snapshot.frames.size == 0) {
        logerror("There is no frame capture to export");
        return FALSE;
    }
    FILE* f = fopen(path, "wb");
    if (!f) {
        logerror("Unable to open \"%s\" for writing", path);
        return FALSE;
    }
    fprintf(f, "{\n  \"format\": \"%s\",\n  \"version\": %d,\n  \"serialized\": %s,\n", SNAPSHOT_FORMAT, SNAPSHOT_VERSION, g_snapshot.serialized ? "true" : "false");
    WriteFields(f, "device", &(g_snapshot.device), "  ");
    fputs(",\n", f);
    WriteFields(f, "settings", &(g_snapshot.settings), "  ");
    fputs(",\n  \"shaders\": [", f);
    for (size_t i = 0; i < g_snapshot.shaders.size; i++) {
        SnapshotShader* s = &(g_snapshot.shaders.data[i]);
        fprintf(f, "%s\n    {\"name\": ", i ? "," : "");
        WriteString(f, s->name);
        fputs(", \"resources\": [", f);
        for (size_t r = 0; r < s->resources.size; r++) {
            SnapshotResource* res = &(s->resources.data[r]);
            fprintf(f, "%s{\"name\": ", r ? ", " : "");
            WriteString(f, res->name);
            fprintf(f, ", \"type\": %u, \"access\": %u, \"bytes\": %llu}", res->type, res->access, (unsigned long long)res->bytes);
        }
        fputs("],\n     ", f);
        WriteFields(f, "stats", &(s->stats), "     ");
        fputs("}", f);
    }
    fputs("\n  ],\n  \"frames\": [", f);
    for (size_t i = 0; i < g_snapshot.frames.size; i++) {
        SnapshotFrame* fr = &(g_snapshot.frames.data[i]);
        fprintf(f, "%s\n    {\"frame\": %llu, \"cpu_frame_ms\": %.6f, \"cpu_record_ms\": %.6f, \"gpu_ms\": %.6f, "
                   "\"total_ms\": %.6f, \"gpu_start_ms\": %.6f, \"idle_before_ms\": %.6f, \"acquire_ms\": %.6f, "
                   "\"barrier_ms\": %.6f, \"barriers\": %u, \"readback_ms\": %.6f, "
                   "\"batches\": %u, \"recompiled\": %u, \"bvh_rebuild\": %u, \"pathtracing\": %u, \"width\": %u, \"height\": %u, "
                   "\"accumulation\": %llu, \"triangles\": %llu, \"vertices\": %llu, \"splats\": %llu, \"meshes\": %llu, "
                   "\"lights\": %llu, \"emissives\": %llu, \"textures\": %llu, \"cpu_memory\": %llu, \"gpu_memory\": %llu,\n     \"passes\": [",
            i ? "," : "", (unsigned long long)fr->frame, fr->cpu_frame_ms, fr->cpu_record_ms, fr->gpu_ms,
            fr->total_ms, fr->gpu_start_ms, fr->idle_before_ms, fr->acquire_ms, fr->barrier_ms, fr->barriers, fr->readback_ms,
            fr->batches, fr->recompiled, fr->bvh_rebuild, fr->pathtracing, fr->width, fr->height,
            (unsigned long long)fr->accumulation, (unsigned long long)fr->triangles, (unsigned long long)fr->vertices,
            (unsigned long long)fr->splats, (unsigned long long)fr->meshes, (unsigned long long)fr->lights,
            (unsigned long long)fr->emissives, (unsigned long long)fr->textures,
            (unsigned long long)fr->cpu_memory, (unsigned long long)fr->gpu_memory);
        for (size_t p = 0; p < fr->passes.size; p++) {
            SnapshotPass* sp = &(fr->passes.data[p]);
            fprintf(f, "%s\n       {\"shader\": %u, \"batch\": %u, \"index\": %u, \"order\": %u, \"threads\": %u, \"groups\": %u, "
                       "\"push\": %u, \"constants\": [%u, %u, %u, %u], \"timed\": %u, \"start_ms\": %.6f, \"end_ms\": %.6f, "
                       "\"barrier_before_ms\": %.6f, \"invocations\": ",
                p ? "," : "", sp->shader, sp->batch, sp->index, sp->order, sp->threads, sp->groups, sp->push,
                sp->constants[0], sp->constants[1], sp->constants[2], sp->constants[3], sp->timed, sp->start_ms, sp->end_ms,
                sp->barrier_before_ms);
            if (sp->has_invocations) fprintf(f, "%llu}", (unsigned long long)sp->invocations);
            else fputs("null}", f);
        }
        fputs("]}", f);
    }
    fputs("\n  ]\n}\n", f);
    BOOL ok = ferror(f) == 0;
    ok = (fclose(f) == 0) && ok;
    if (ok) loginfo("Exported frame capture to \"%s\"", path);
    else logerror("Unable to write frame capture to \"%s\"", path);
    return ok;
}

// TODO: move this tiny json reader to easyc probably

typedef enum { J_NULL, J_BOOL, J_NUMBER, J_STRING, J_ARRAY, J_OBJECT } JType;

typedef struct JValue {
    JType type;
    double number;
    char* string;
    size_t count;
    struct JValue* items;
    char** keys;
} JValue;

typedef struct {
    const char* at;
    const char* end;
    BOOL failed;
    int depth;
} JReader;

static void JFree(JValue* v) {
    if (v->string) EZ_FREE(v->string);
    for (size_t i = 0; i < v->count; i++) {
        JFree(&(v->items[i]));
        if (v->keys && v->keys[i]) EZ_FREE(v->keys[i]);
    }
    if (v->items) EZ_FREE(v->items);
    if (v->keys) EZ_FREE(v->keys);
    *v = (JValue){ 0 };
}

static void JSkip(JReader* r) {
    while (r->at < r->end && (*r->at == ' ' || *r->at == '\n' || *r->at == '\r' || *r->at == '\t')) r->at++;
}

static char* JParseString(JReader* r) {
    if (r->at >= r->end || *r->at != '"') { r->failed = TRUE; return NULL; }
    r->at++;
    size_t cap = 32, len = 0;
    char* out = EZ_ALLOC(cap, 1);
    while (r->at < r->end && *r->at != '"') {
        char c = *r->at++;
        if (c == '\\' && r->at < r->end) {
            char e = *r->at++;
            switch (e) {
                case 'n': c = '\n'; break;
                case 'r': c = '\r'; break;
                case 't': c = '\t'; break;
                case 'b': c = '\b'; break;
                case 'f': c = '\f'; break;
                case 'u': {
                    unsigned code = 0;
                    for (int k = 0; k < 4 && r->at < r->end; k++, r->at++) {
                        char h = *r->at;
                        code = code * 16 + (unsigned)(h >= '0' && h <= '9' ? h - '0' : (h | 32) - 'a' + 10);
                    }
                    c = code < 0x80 ? (char)code : '?';
                } break;
                default: c = e; break;
            }
        }
        if (len + 2 > cap) {
            out = EZ_REALLOC(out, cap * 2, 1);
            cap *= 2;
        }
        out[len++] = c;
    }
    if (r->at >= r->end) { r->failed = TRUE; EZ_FREE(out); return NULL; }
    r->at++;
    out[len] = '\0';
    return out;
}

static void JParseValue(JReader* r, JValue* out);

static void JAppend(JValue* container, size_t* cap, JValue* item, char* key) {
    if (container->count + 1 > *cap) {
        size_t ncap = *cap ? *cap * 2 : 8;
        container->items = container->items ? EZ_REALLOC(container->items, ncap, sizeof(JValue)) : EZ_ALLOC(ncap, sizeof(JValue));
        if (container->type == J_OBJECT)
            container->keys = container->keys ? EZ_REALLOC(container->keys, ncap, sizeof(char*)) : EZ_ALLOC(ncap, sizeof(char*));
        *cap = ncap;
    }
    container->items[container->count] = *item;
    if (container->type == J_OBJECT) container->keys[container->count] = key;
    container->count++;
}

static void JParseValue(JReader* r, JValue* out) {
    *out = (JValue){ 0 };
    JSkip(r);
    if (r->at >= r->end || ++r->depth > 64) { r->failed = TRUE; return; }
    char c = *r->at;
    if (c == '{' || c == '[') {
        out->type = c == '{' ? J_OBJECT : J_ARRAY;
        char close = c == '{' ? '}' : ']';
        r->at++;
        size_t cap = 0;
        JSkip(r);
        if (r->at < r->end && *r->at == close) {
            r->at++;
        } else {
            while (!r->failed) {
                char* key = NULL;
                JSkip(r);
                if (out->type == J_OBJECT) {
                    key = JParseString(r);
                    JSkip(r);
                    if (r->failed || r->at >= r->end || *r->at != ':') { r->failed = TRUE; if (key) EZ_FREE(key); break; }
                    r->at++;
                }
                JValue item;
                JParseValue(r, &item);
                JAppend(out, &cap, &item, key);
                JSkip(r);
                if (r->at < r->end && *r->at == ',') { r->at++; continue; }
                if (r->at < r->end && *r->at == close) { r->at++; break; }
                r->failed = TRUE;
            }
        }
    } else if (c == '"') {
        out->type = J_STRING;
        out->string = JParseString(r);
    } else if (r->end - r->at >= 4 && strncmp(r->at, "true", 4) == 0) {
        out->type = J_BOOL; out->number = 1.0; r->at += 4;
    } else if (r->end - r->at >= 5 && strncmp(r->at, "false", 5) == 0) {
        out->type = J_BOOL; out->number = 0.0; r->at += 5;
    } else if (r->end - r->at >= 4 && strncmp(r->at, "null", 4) == 0) {
        out->type = J_NULL; r->at += 4;
    } else {
        char* stop = NULL;
        out->type = J_NUMBER;
        out->number = strtod(r->at, &stop);
        if (stop == r->at) r->failed = TRUE;
        else r->at = stop;
    }
    r->depth--;
}

static JValue* JGet(JValue* object, const char* key) {
    if (!object || object->type != J_OBJECT) return NULL;
    for (size_t i = 0; i < object->count; i++)
        if (object->keys[i] && strcmp(object->keys[i], key) == 0) return &(object->items[i]);
    return NULL;
}

static double JNumber(JValue* object, const char* key, double fallback) {
    JValue* v = JGet(object, key);
    return v && (v->type == J_NUMBER || v->type == J_BOOL) ? v->number : fallback;
}

static void JFields(JValue* object, ARRLIST_SnapshotField* out) {
    if (!object || object->type != J_OBJECT) return;
    for (size_t i = 0; i < object->count; i++) {
        SnapshotField f = { 0 };
        snprintf(f.key, sizeof(f.key), "%s", object->keys[i] ? object->keys[i] : "");
        if (object->items[i].type == J_STRING) snprintf(f.value, sizeof(f.value), "%s", object->items[i].string ? object->items[i].string : "");
        else if (object->items[i].type == J_NUMBER) snprintf(f.value, sizeof(f.value), "%.10g", object->items[i].number);
        ARRLIST_SnapshotField_add(out, f);
    }
}

BOOL FrameCaptureImport(const char* path) {
    if (g_capturing) {
        logerror("Cannot import a frame capture while capturing");
        return FALSE;
    }
    FILE* f = fopen(path, "rb");
    if (!f) {
        logerror("Unable to open frame capture \"%s\"", path);
        return FALSE;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    if (size <= 0) {
        fclose(f);
        logerror("Frame capture \"%s\" is empty", path);
        return FALSE;
    }
    char* text = EZ_ALLOC((size_t)size + 1, 1);
    size_t got = fread(text, 1, (size_t)size, f);
    fclose(f);
    JReader reader = { text, text + got, FALSE, 0 };
    JValue root;
    JParseValue(&reader, &root);
    EZ_FREE(text);
    JValue* format = JGet(&root, "format");
    if (reader.failed || root.type != J_OBJECT || !format || format->type != J_STRING || strcmp(format->string, SNAPSHOT_FORMAT) != 0) {
        logerror("\"%s\" is not a prism frame capture", path);
        JFree(&root);
        return FALSE;
    }
    if ((int)JNumber(&root, "version", 0) > SNAPSHOT_VERSION) logwarn("Frame capture \"%s\" was written by a newer version - some data may be missing", path);

    Snapshot s = { 0 };
    snprintf(s.source, sizeof(s.source), "%s", path);
    s.serialized = JNumber(&root, "serialized", 0) != 0.0;
    JFields(JGet(&root, "device"), &(s.device));
    JFields(JGet(&root, "settings"), &(s.settings));
    JValue* shaders = JGet(&root, "shaders");
    if (shaders && shaders->type == J_ARRAY) {
        for (size_t i = 0; i < shaders->count; i++) {
            JValue* js = &(shaders->items[i]);
            SnapshotShader sh = { 0 };
            JValue* name = JGet(js, "name");
            snprintf(sh.name, sizeof(sh.name), "%s", name && name->type == J_STRING ? name->string : "?");
            JValue* res = JGet(js, "resources");
            if (res && res->type == J_ARRAY) {
                for (size_t r = 0; r < res->count; r++) {
                    SnapshotResource rr = { 0 };
                    JValue* rn = JGet(&(res->items[r]), "name");
                    snprintf(rr.name, sizeof(rr.name), "%s", rn && rn->type == J_STRING ? rn->string : "?");
                    rr.type = (uint32_t)JNumber(&(res->items[r]), "type", 0);
                    rr.access = (uint32_t)JNumber(&(res->items[r]), "access", 0);
                    rr.bytes = (uint64_t)JNumber(&(res->items[r]), "bytes", 0);
                    ARRLIST_SnapshotResource_add(&(sh.resources), rr);
                }
            }
            JFields(JGet(js, "stats"), &(sh.stats));
            ARRLIST_SnapshotShader_add(&(s.shaders), sh);
        }
    }
    JValue* frames = JGet(&root, "frames");
    if (frames && frames->type == J_ARRAY) {
        for (size_t i = 0; i < frames->count; i++) {
            JValue* jf = &(frames->items[i]);
            SnapshotFrame fr = { 0 };
            fr.frame = (uint64_t)JNumber(jf, "frame", 0);
            fr.cpu_frame_ms = JNumber(jf, "cpu_frame_ms", 0);
            fr.cpu_record_ms = JNumber(jf, "cpu_record_ms", 0);
            fr.gpu_ms = JNumber(jf, "gpu_ms", 0);
            fr.total_ms = JNumber(jf, "total_ms", fr.gpu_ms);
            fr.gpu_start_ms = JNumber(jf, "gpu_start_ms", 0);
            fr.idle_before_ms = JNumber(jf, "idle_before_ms", -1);
            fr.acquire_ms = JNumber(jf, "acquire_ms", 0);
            fr.barrier_ms = JNumber(jf, "barrier_ms", 0);
            fr.barriers = (uint32_t)JNumber(jf, "barriers", 0);
            fr.readback_ms = JNumber(jf, "readback_ms", 0);
            fr.batches = (uint32_t)JNumber(jf, "batches", 0);
            fr.recompiled = (uint32_t)JNumber(jf, "recompiled", 0);
            fr.bvh_rebuild = (uint32_t)JNumber(jf, "bvh_rebuild", 0);
            fr.pathtracing = (uint32_t)JNumber(jf, "pathtracing", 0);
            fr.width = (uint32_t)JNumber(jf, "width", 0);
            fr.height = (uint32_t)JNumber(jf, "height", 0);
            fr.accumulation = (uint64_t)JNumber(jf, "accumulation", 0);
            fr.triangles = (uint64_t)JNumber(jf, "triangles", 0);
            fr.vertices = (uint64_t)JNumber(jf, "vertices", 0);
            fr.splats = (uint64_t)JNumber(jf, "splats", 0);
            fr.meshes = (uint64_t)JNumber(jf, "meshes", 0);
            fr.lights = (uint64_t)JNumber(jf, "lights", 0);
            fr.emissives = (uint64_t)JNumber(jf, "emissives", 0);
            fr.textures = (uint64_t)JNumber(jf, "textures", 0);
            fr.cpu_memory = (uint64_t)JNumber(jf, "cpu_memory", 0);
            fr.gpu_memory = (uint64_t)JNumber(jf, "gpu_memory", 0);
            JValue* passes = JGet(jf, "passes");
            if (passes && passes->type == J_ARRAY) {
                for (size_t p = 0; p < passes->count; p++) {
                    JValue* jp = &(passes->items[p]);
                    SnapshotPass sp = { 0 };
                    sp.shader = (uint32_t)JNumber(jp, "shader", 0);
                    if (sp.shader >= s.shaders.size) continue; // malformed reference
                    sp.batch = (uint32_t)JNumber(jp, "batch", 0);
                    sp.index = (uint32_t)JNumber(jp, "index", 0);
                    sp.order = (uint32_t)JNumber(jp, "order", (double)p);
                    sp.threads = (uint32_t)JNumber(jp, "threads", 0);
                    sp.groups = (uint32_t)JNumber(jp, "groups", 0);
                    sp.push = (uint32_t)JNumber(jp, "push", 0);
                    JValue* c = JGet(jp, "constants");
                    if (c && c->type == J_ARRAY)
                        for (size_t k = 0; k < c->count && k < 4; k++) sp.constants[k] = (uint32_t)c->items[k].number;
                    sp.timed = (uint32_t)JNumber(jp, "timed", 1);
                    sp.start_ms = JNumber(jp, "start_ms", 0);
                    sp.end_ms = JNumber(jp, "end_ms", 0);
                    sp.barrier_before_ms = JNumber(jp, "barrier_before_ms", 0);
                    JValue* inv = JGet(jp, "invocations");
                    if (inv && inv->type == J_NUMBER) {
                        sp.has_invocations = 1;
                        sp.invocations = (uint64_t)inv->number;
                    }
                    ARRLIST_SnapshotPass_add(&(fr.passes), sp);
                }
            }
            ARRLIST_SnapshotFrame_add(&(s.frames), fr);
        }
    }
    JFree(&root);
    if (s.frames.size == 0) {
        logerror("Frame capture \"%s\" contains no frames", path);
        FreeSnapshot(&s);
        return FALSE;
    }
    FreeSnapshot(&g_snapshot);
    g_snapshot = s;
    g_has_snapshot = TRUE;
    loginfo("Imported frame capture \"%s\" (%u frames)", path, (unsigned)s.frames.size);
    return TRUE;
}
