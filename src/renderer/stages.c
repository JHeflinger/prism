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
            (VulkanPushConstants){
                elements, radix_bits,
                splats, 0}});
    RenderGraphAdd(
        &(r->graph),
        "history",
        (ShaderPassDetails){
            history_threads, TRUE,
            (VulkanPushConstants){
                workgroups, radix_bits,
                splats, 0}});
    RenderGraphAdd(
        &(r->graph),
        "scatter",
        (ShaderPassDetails){
            elements, TRUE,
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
            (VulkanPushConstants){
                elements, 0,
                splats, 0}});
    for (int radix = 0; radix < 32; radix += 4) RadixBVHStages(splats, radix);
    RenderGraphAdd(
        &(r->graph),
        "leaves",
        (ShaderPassDetails){
            elements, TRUE,
            (VulkanPushConstants){
                elements, 0,
                splats, 0}});
    RenderGraphAdd(
        &(r->graph),
        "bvh",
        (ShaderPassDetails){
            elements, TRUE,
            (VulkanPushConstants){
                elements, 0,
                splats, 0}});
    RenderGraphAdd(
        &(r->graph),
        "rebind",
        (ShaderPassDetails){
            elements, TRUE,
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
            (VulkanPushConstants){
                elements, 0,
                splats, 0}});
    for (int radix = 0; radix < 32; radix += 4) RadixBVHStages(splats, radix);
    RenderGraphAdd(
        &(r->graph),
        "leaves",
        (ShaderPassDetails){
            elements, TRUE,
            (VulkanPushConstants){
                elements, 0,
                splats, 0}});
    RenderGraphAdd(
        &(r->graph),
        "bvh",
        (ShaderPassDetails){
            elements, TRUE,
            (VulkanPushConstants){
                elements, 0,
                splats, 0}});
    RenderGraphAdd(
        &(r->graph),
        "rebind",
        (ShaderPassDetails){
            elements, TRUE,
            (VulkanPushConstants){
                elements, 0,
                splats, 0}});
}

void PreviewStage() {
    RenderGraphNativeAdd(&(RawRendererRef()->graph), "default");
}

void OverlayStage() {
    RenderGraphNativeAdd(&(RawRendererRef()->graph), "analyze");
    RenderGraphNativeAdd(&(RawRendererRef()->graph), "overlay");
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
    OverlayStage();
}
