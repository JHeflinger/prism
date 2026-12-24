#include "stages.h"
#include "renderer/renderer.h"
#include "renderer/rgraph.h"
#include "renderer/rmath.h"

static void RadixBVHStages(BOOL splats, uint32_t radix_bits) {
    Renderer* r = RawRendererRef();
    uint32_t elements = splats ? r->geometry.splats.size : r->geometry.triangles.size;
    uint32_t workgroups = (elements + INVOCATION_GROUP_SIZE - 1) / INVOCATION_GROUP_SIZE;
    uint32_t history_threads = workgroups * 16;
    RenderGraphAdd(
        &(r->graph),
        "histogram",
        (ShaderPassDetails){
            elements, TRUE,
            NO_CONCURRENT_GROUP,
            (IndirectDetails){ INVALID_RESOURCE, 0 },
            (VulkanPushConstants){
                elements, radix_bits,
                splats, 0}});
    RenderGraphAdd(
        &(r->graph),
        "history",
        (ShaderPassDetails){
            history_threads, TRUE,
            NO_CONCURRENT_GROUP,
            (IndirectDetails){ INVALID_RESOURCE, 0 },
            (VulkanPushConstants){
                workgroups, radix_bits,
                splats, 0}});
    RenderGraphAdd(
        &(r->graph),
        "scatter",
        (ShaderPassDetails){
            elements, TRUE,
            NO_CONCURRENT_GROUP,
            (IndirectDetails){ INVALID_RESOURCE, 0 },
            (VulkanPushConstants){
                elements, radix_bits,
                splats, 0}});
}

void VertexStage() {
    Renderer* r = RawRendererRef();
    uint32_t nverts = (uint32_t)r->geometry.vertices.size;
    uint32_t ntris = (r->geometry.normals.size > 0 || r->geometry.changes.update_bvh) ? (uint32_t)r->geometry.triangles.size : 0;
    uint32_t nsplats = r->geometry.changes.update_bvh ? (uint32_t)r->geometry.splats.size : 0;
    uint32_t nsss = SubsurfacePoseItems();
    uint32_t invocations = MAX(ntris, MAX(nsplats, MAX(nverts, nsss)));
    RenderGraphAdd(
        &(r->graph),
        "vertex",
        (ShaderPassDetails){
            invocations, TRUE,
            NO_CONCURRENT_GROUP,
            (IndirectDetails){ INVALID_RESOURCE, 0 },
            (VulkanPushConstants){
                r->geometry.meshes.size,
                nverts, nsplats, ntris}});
}

void TriangleBVHStage() {
    Renderer* r = RawRendererRef();
    BOOL splats = FALSE;
    uint32_t elements = splats ? r->geometry.splats.size : r->geometry.triangles.size;
    RenderGraphAdd(
        &(r->graph),
        "centroids",
        (ShaderPassDetails){
            elements, TRUE,
            NO_CONCURRENT_GROUP,
            (IndirectDetails){ INVALID_RESOURCE, 0 },
            (VulkanPushConstants){
                elements, 0,
                splats, 0}});
    for (int radix = 0; radix < 32; radix += 4) RadixBVHStages(splats, radix);
    RenderGraphAdd(
        &(r->graph),
        "leaves",
        (ShaderPassDetails){
            elements, TRUE,
            NO_CONCURRENT_GROUP,
            (IndirectDetails){ INVALID_RESOURCE, 0 },
            (VulkanPushConstants){
                elements, 0,
                splats, 0}});
    RenderGraphAdd(
        &(r->graph),
        "bvh",
        (ShaderPassDetails){
            elements, TRUE,
            NO_CONCURRENT_GROUP,
            (IndirectDetails){ INVALID_RESOURCE, 0 },
            (VulkanPushConstants){
                elements, 0,
                splats, 0}});
    RenderGraphAdd(
        &(r->graph),
        "rebind",
        (ShaderPassDetails){
            elements, TRUE,
            NO_CONCURRENT_GROUP,
            (IndirectDetails){ INVALID_RESOURCE, 0 },
            (VulkanPushConstants){
                elements, 0,
                splats, 0}});
}

void SplatBVHStage() {
    Renderer* r = RawRendererRef();
    BOOL splats = TRUE;
    uint32_t elements = splats ? r->geometry.splats.size : r->geometry.triangles.size;
    RenderGraphAdd(
        &(r->graph),
        "centroids",
        (ShaderPassDetails){
            elements, TRUE,
            NO_CONCURRENT_GROUP,
            (IndirectDetails){ INVALID_RESOURCE, 0 },
            (VulkanPushConstants){
                elements, 0,
                splats, 0}});
    for (int radix = 0; radix < 32; radix += 4) RadixBVHStages(splats, radix);
    RenderGraphAdd(
        &(r->graph),
        "leaves",
        (ShaderPassDetails){
            elements, TRUE,
            NO_CONCURRENT_GROUP,
            (IndirectDetails){ INVALID_RESOURCE, 0 },
            (VulkanPushConstants){
                elements, 0,
                splats, 0}});
    RenderGraphAdd(
        &(r->graph),
        "bvh",
        (ShaderPassDetails){
            elements, TRUE,
            NO_CONCURRENT_GROUP,
            (IndirectDetails){ INVALID_RESOURCE, 0 },
            (VulkanPushConstants){
                elements, 0,
                splats, 0}});
    RenderGraphAdd(
        &(r->graph),
        "rebind",
        (ShaderPassDetails){
            elements, TRUE,
            NO_CONCURRENT_GROUP,
            (IndirectDetails){ INVALID_RESOURCE, 0 },
            (VulkanPushConstants){
                elements, 0,
                splats, 0}});
}

void PreviewStage() {
    RenderGraphNativeAdd(&(RawRendererRef()->graph), "default");
}

void AnalyzeStage() {
    RenderGraphNativeAdd(&(RawRendererRef()->graph), "analyze");
}

void OverlayStage() {
    RenderGraphNativeAdd(&(RawRendererRef()->graph), "overlay");
}

void PathtraceStage() {
    RenderGraphNativeAdd(&(RawRendererRef()->graph), "path");
}

void TonemapStage() {
    RenderGraphNativeAdd(&(RawRendererRef()->graph), "tonemap");
}

void DenoiseStage() {
    Renderer* r = RawRendererRef();
    uint32_t pixels = (uint32_t)RawRendererRef()->dimensions.x * (uint32_t)RawRendererRef()->dimensions.y;
    uint32_t iterations = (uint32_t)RendererCamera()->config.denoiseiterations;
    if (iterations > 10) iterations = 10;
    iterations = 2 + iterations;
    for (uint32_t pass = 0; pass < iterations; pass++) {
        RenderGraphAdd(
            &(r->graph),
            "denoise",
            (ShaderPassDetails){
                pixels, TRUE,
                NO_CONCURRENT_GROUP,
                (IndirectDetails){ INVALID_RESOURCE, 0 },
                (VulkanPushConstants){
                    pass, iterations,
                    0, 0}});
    }
}

#include "renderer/vulkan/vresource.h"
static void IndirectTestStage() { // TODO: delete
    Renderer* r = RawRendererRef();
    uint32_t pixels = (uint32_t)r->dimensions.x * (uint32_t)r->dimensions.y;
    VulkanResourceHandle args = FindResource("IndirectArgsSSBO");
    IndirectDetails direct = (IndirectDetails){ INVALID_RESOURCE, 0 };

    // zero every queue counter
    RenderGraphAdd(&(r->graph), "args",
        (ShaderPassDetails){ 1, TRUE, NO_CONCURRENT_GROUP, direct, (VulkanPushConstants){ 0x0, 0xF, 0, 0 }});
    // queue the even columns
    RenderGraphAdd(&(r->graph), "test_push",
        (ShaderPassDetails){ pixels, FALSE, NO_CONCURRENT_GROUP, direct, (VulkanPushConstants){ 0 }});
    // args[0] = groups for queue 0
    RenderGraphAdd(&(r->graph), "args",
        (ShaderPassDetails){ 1, TRUE, NO_CONCURRENT_GROUP, direct, (VulkanPushConstants){ 0x1, 0x0, 0, 0 }});
    // paint them, sized by args[0] (byte offset 0)
    RenderGraphAdd(&(r->graph), "test_paint",
        (ShaderPassDetails){ 0, FALSE, NO_CONCURRENT_GROUP, (IndirectDetails){ args, 0 }, (VulkanPushConstants){ 0 }});
}

void WavefrontStage() {
    //IndirectTestStage();
    PathtraceStage();
}

void PreviewPipeline() {
    Renderer* r = RawRendererRef();
    if (r->geometry.changes.update_bvh) {
        r->geometry.changes.update_bvh--;
        VertexStage();
        TriangleBVHStage();
        SplatBVHStage();
    }
    PreviewStage();
    AnalyzeStage();
    OverlayStage();
}

void PathtracePipeline() {
    Renderer* r = RawRendererRef();
    if (r->geometry.changes.update_bvh) {
        r->geometry.changes.update_bvh--;
        VertexStage();
        TriangleBVHStage();
        SplatBVHStage();
    }
    if (RendererCamera()->config.flags & WAVEFRONT_SHADER_FLAG) {
        WavefrontStage();
    } else {
        PathtraceStage(); // TODO: eventually depreciate
    }
    if (RendererCamera()->config.denoise && (RendererCamera()->config.flags & DENOISE_SHADER_FLAG)) DenoiseStage();
    TonemapStage();
    if (!(RendererCamera()->config.flags & HEADLESS_SHADER_FLAG)) AnalyzeStage();
}
