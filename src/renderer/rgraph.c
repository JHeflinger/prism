#include "rgraph.h"
#include "renderer/vulkan/vresource.h"
#include "renderer/vulkan/vshaders.h"
#include "renderer/vulkan/vutils.h"
#include "renderer/framecapture.h"
#include "renderer/renderer.h"
#include <util/logger.h>

static BOOL UsageReads(VulkanBoundVariable* v) {
    return v->usage == READ_ONLY || v->usage == READ_WRITE;
}

static BOOL UsageWrites(VulkanBoundVariable* v) {
    return v->usage == WRITE_ONLY || v->usage == READ_WRITE;
}

static BOOL ShaderWrites(ShaderPass* pass, VulkanResourceHandle handle) {
    VulkanShader* shader = ShaderRef(pass->handle);
    for (size_t i = 0; i < shader->variables[0].size; i++) {
        VulkanBoundVariable* v = &(shader->variables[0].data[i]);
        if (v->handle == handle && UsageWrites(v)) return TRUE;
    }
    return FALSE;
}

static BOOL PassesConflict(ShaderPass* a, ShaderPass* b) {
    if (a->details.indirect.handle != INVALID_RESOURCE && ShaderWrites(b, a->details.indirect.handle)) return TRUE; // a dispatches from args b writes
    if (b->details.indirect.handle != INVALID_RESOURCE && ShaderWrites(a, b->details.indirect.handle)) return TRUE; // a overwrites args b dispatches from
    if (a->details.group != NO_CONCURRENT_GROUP && a->details.group == b->details.group) return FALSE;
    VulkanShader* sa = ShaderRef(a->handle);
    VulkanShader* sb = ShaderRef(b->handle);
    for (size_t i = 0; i < sa->variables[0].size; i++) {
        VulkanBoundVariable* va = &(sa->variables[0].data[i]);
        for (size_t j = 0; j < sb->variables[0].size; j++) {
            VulkanBoundVariable* vb = &(sb->variables[0].data[j]);
            if (va->handle != vb->handle) continue;
            if ((UsageReads(va) && UsageWrites(vb)) ||
                (UsageWrites(va) && UsageReads(vb)) ||
                (UsageWrites(va) && UsageWrites(vb)))
                return TRUE;
        }
    }
    return FALSE;
}

void RenderGraphAdd(RenderGraph* graph, const char* name, ShaderPassDetails details) {
    EZ_ASSERT(graph, "Cannot operate on a null graph!");
    if (!IsShaderRegistered(name)) {
        logerror("Cannot add the shader \"%s\" to the render graph without registering it!", name);
        return;
    }
    ARRLIST_ShaderPass_add(&(graph->serial), (ShaderPass){ details, ShaderHandle(name) });
    if ((!graph->changed &&
        graph->serial.size <= graph->cached.size &&
        memcmp(
            &(graph->serial.data[graph->serial.size - 1]),
            &(graph->cached.data[graph->serial.size - 1]),
            sizeof(ShaderPass)) != 0) ||
        graph->serial.size > graph->cached.size) {
        graph->changed = TRUE;
    }
}

void RenderGraphNativeAdd(RenderGraph* graph, const char* name) {
    EZ_ASSERT(graph, "Cannot operate on a null graph!");
    uint32_t pixels = (uint32_t)RawRendererRef()->dimensions.x * (uint32_t)RawRendererRef()->dimensions.y;
    ShaderPassDetails details = (ShaderPassDetails){ pixels, FALSE, NO_CONCURRENT_GROUP, (IndirectDetails){ INVALID_RESOURCE, 0 }, (VulkanPushConstants){ 0 }};
    RenderGraphAdd(graph, name, details);
}

void CompileRenderGraph(RenderGraph* graph) {
    EZ_ASSERT(graph, "Cannot operate on a null graph!");
    if (!graph->changed && graph->cached.size == graph->serial.size) {
        ARRLIST_ShaderPass_wipe(&(graph->serial));
        graph->recompiled = FALSE;
        return;
    }
    graph->recompiled = TRUE;
    for (size_t i = 0; i < graph->batches.size; i++)
        ARRLIST_ShaderPass_clear(&(graph->batches.data[i].shaders));
    ARRLIST_ShaderBatch_clear(&(graph->batches));
    for (size_t serial_index = 0; serial_index < graph->serial.size; serial_index++) {
        ShaderPass* pass = &(graph->serial.data[serial_index]);
        size_t found = (size_t)-1;
        for (int batch_index = ((int)(graph->batches.size)) - 1; batch_index >= 0 && found == (size_t)-1; batch_index--) {
            ShaderBatch* batch = &(graph->batches.data[batch_index]);
            for (size_t shader_index = 0; shader_index < batch->shaders.size; shader_index++) {
                if (PassesConflict(pass, &(batch->shaders.data[shader_index]))) {
                    found = batch_index;
                    break;
                }
            }
        }
        size_t batch = found == (size_t)-1 ? 0 : found + 1;
        while (batch >= graph->batches.size) ARRLIST_ShaderBatch_add(&(graph->batches), (ShaderBatch){ 0 });
        ARRLIST_ShaderPass_add(&(graph->batches.data[batch].shaders), *pass);
    }
    ARRLIST_ShaderPass_clear(&(graph->cached));
    graph->cached = graph->serial;
    graph->serial = (ARRLIST_ShaderPass){ 0 };
    graph->changed = FALSE;
}

void RecordRenderGraph(RenderGraph* graph, VkCommandBuffer command) {
    EZ_ASSERT(graph, "Cannot operate on a null graph!");

    // reset command
    vkResetCommandBuffer(command, 0);

    // begin command
    VkCommandBufferBeginInfo beginInfo = { 0 };
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    VkResult result = vkBeginCommandBuffer(command, &beginInfo);
    EZ_ASSERT(result == VK_SUCCESS, "Failed to begin recording command buffer!");

    // frame capture: resets this slot's queries and stamps the start of the frame
    FrameCaptureRecordBegin(command, graph, graph->recompiled);

    // ownership aquisition
    FlushTransferBarriers(command);

    // record shaders
    for (size_t i = 0; i < graph->batches.size; i++) {
        ShaderBatch* batch = &(graph->batches.data[i]);
        for (size_t j = 0; j < batch->shaders.size; j++) {
            if (j > 0 && FrameCaptureSerializing()) VUTIL_RecordGeneralBarrier(command);
            VulkanShader* shader = ShaderRef(batch->shaders.data[j].handle);
            vkCmdBindPipeline(
                command,
                VK_PIPELINE_BIND_POINT_COMPUTE,
                shader->pipe.pipeline);
            vkCmdBindDescriptorSets(
                command,
                VK_PIPELINE_BIND_POINT_COMPUTE,
                shader->pipe.layout, 0, 1,
                &(shader->descriptors.sets[RawRendererRef()->swapchain.index]),
                0, NULL);
            if (batch->shaders.data[j].details.push) {
                vkCmdPushConstants(
                    command,
                    shader->pipe.layout,
                    VK_SHADER_STAGE_COMPUTE_BIT,
                    0, sizeof(VulkanPushConstants),
                    &(batch->shaders.data[j].details.constants));
            }
            uint32_t threads = batch->shaders.data[j].details.threads;
            FrameCaptureRecordPassBegin(command, i, j, &(batch->shaders.data[j]));
            ShaderPassDetails* d = &(batch->shaders.data[j].details);
            if (d->indirect.handle != INVALID_RESOURCE)
                vkCmdDispatchIndirect(command, ResourceBuffers(d->indirect.handle)->buffer, d->indirect.offset);
            else
                vkCmdDispatch(command, (threads + INVOCATION_GROUP_SIZE - 1) / INVOCATION_GROUP_SIZE, 1, 1);
            FrameCaptureRecordPassEnd(command);
        }
        VUTIL_RecordGeneralBarrier(command);
    }

    // copy readable resources to staging
    StageReadableBarriers(command);

    // frame capture: the command buffer is complete
    FrameCaptureRecordEnd(command);

    // end command
    result = vkEndCommandBuffer(command);
    if (result != VK_SUCCESS) {
        EZ_FATAL("Failed to record command!");
    }
}

void DestroyRenderGraph(RenderGraph* graph) {
    EZ_ASSERT(graph, "Cannot operate on a null graph!");
    for (size_t i = 0; i < graph->batches.size; i++)
        ARRLIST_ShaderPass_clear(&(graph->batches.data[i].shaders));
    ARRLIST_ShaderBatch_clear(&(graph->batches));
    ARRLIST_ShaderPass_clear(&(graph->cached));
    ARRLIST_ShaderPass_clear(&(graph->serial));
}

void PrintRenderGraph(RenderGraph* graph) {
    EZ_WARN("Compiled rendergraph!");
    for (size_t i = 0; i < graph->batches.size; i++) {
        ShaderBatch* batch = &(graph->batches.data[i]);
        EZ_INFO("BATCH %d:", (int)(i + 1));
        for (size_t j = 0; j < batch->shaders.size; j++) {
            VulkanShader* shader = ShaderRef(batch->shaders.data[j].handle);
            EZ_INFO("\t%s", shader->filename);
        }
    }
}
