#include "rgraph.h"
#include "renderer/vulkan/vresource.h"
#include "renderer/vulkan/vshaders.h"
#include "renderer/vulkan/vutils.h"
#include "renderer/framecapture.h"
#include "renderer/renderer.h"
#include <util/logger.h>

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
    for (size_t i = 0; i < graph->batches.size; i++) {
        ARRLIST_ShaderPass_clear(&(graph->batches.data[i].shaders));
        ARRLIST_VulkanResourceHandle_clear(&(graph->batches.data[i].reads));
        ARRLIST_VulkanResourceHandle_clear(&(graph->batches.data[i].writes));
        ARRLIST_uint32_t_clear(&(graph->batches.data[i].rgroups));
        ARRLIST_uint32_t_clear(&(graph->batches.data[i].wgroups));
    }
    ARRLIST_ShaderBatch_clear(&(graph->batches));
    for (size_t serial_index = 0; serial_index < graph->serial.size; serial_index++) {
        ShaderPass pass = graph->serial.data[serial_index];
        VulkanShader* shader = ShaderRef(pass.handle);
        size_t found = (size_t)-1;
        for (int batch_index = ((int)(graph->batches.size)) - 1; batch_index >= 0 && found == (size_t)-1; batch_index--) {
            ShaderBatch* batch = &(graph->batches.data[batch_index]);
            for (size_t bound_index = 0; bound_index < shader->variables[0].size && found == (size_t)-1; bound_index++) {
                VulkanBoundVariable* vbv = &(shader->variables[0].data[bound_index]);
                if (vbv->usage == READ_ONLY || vbv->usage == READ_WRITE || vbv->usage == WRITE_ONLY) {
                    for (size_t write_index = 0; write_index < batch->writes.size; write_index++) {
                        if (pass.details.group != NO_CONCURRENT_GROUP && pass.details.group == batch->wgroups.data[write_index]) continue;
                        if (batch->writes.data[write_index] == vbv->handle) {
                            found = batch_index;
                            break;
                        }
                    }
                }
                if (vbv->usage == WRITE_ONLY || vbv->usage == READ_WRITE) {
                    for (size_t read_index = 0; read_index < batch->reads.size; read_index++) {
                        if (pass.details.group != NO_CONCURRENT_GROUP && pass.details.group == batch->rgroups.data[read_index]) continue;
                        if (batch->reads.data[read_index] == vbv->handle) {
                            found = batch_index;
                            break;
                        }
                    }
                }
            }
        }
        size_t batch = found == (size_t)-1 ? 0 : found + 1;
        while (batch >= graph->batches.size) ARRLIST_ShaderBatch_add(&(graph->batches), (ShaderBatch){ 0 });
        ShaderBatch* addto = &(graph->batches.data[batch]);
        ARRLIST_ShaderPass_add(&(addto->shaders), pass);
        for (size_t bound_index = 0; bound_index < shader->variables[0].size; bound_index++) {
            VulkanBoundVariable* vbv = &(shader->variables[0].data[bound_index]);
            if (vbv->usage == READ_ONLY || vbv->usage == READ_WRITE) {
                ARRLIST_VulkanResourceHandle_add(&(addto->reads), vbv->handle);
                ARRLIST_uint32_t_add(&(addto->rgroups), pass.details.group);
            }
            if (vbv->usage == WRITE_ONLY || vbv->usage == READ_WRITE) {
                ARRLIST_VulkanResourceHandle_add(&(addto->writes), vbv->handle);
                ARRLIST_uint32_t_add(&(addto->wgroups), pass.details.group);
            }
        }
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
    for (size_t i = 0; i < graph->batches.size; i++) {
        ARRLIST_ShaderPass_clear(&(graph->batches.data[i].shaders));
        ARRLIST_VulkanResourceHandle_clear(&(graph->batches.data[i].reads));
        ARRLIST_VulkanResourceHandle_clear(&(graph->batches.data[i].writes));
        ARRLIST_uint32_t_clear(&(graph->batches.data[i].rgroups));
        ARRLIST_uint32_t_clear(&(graph->batches.data[i].wgroups));
    }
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
