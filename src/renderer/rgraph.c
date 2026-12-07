#include "rgraph.h"
#include "renderer/shader.h"
#include <util/logger.h>

IMPL_ARRLIST(ShaderPass);
IMPL_ARRLIST(ShaderBatch);

void RenderGraphAdd(RenderGraph* graph, const char* name, ShaderPassDetails details) {
    EZ_ASSERT(graph, "Cannot operate on a null graph!");
    if (!IsShaderRegistered(name)) {
        logerror("Cannot add the shader \"%s\" to the render graph without registering it!", name);
        return;
    }
    ARRLIST_ShaderPass_add(&(graph->serial), (ShaderPass){ details, ShaderHandle(name) });
}

void RenderGraphNativeAdd(RenderGraph* graph, const char* name) {
    EZ_ASSERT(graph, "Cannot operate on a null graph!");
    // TODO:
}

void CompileRenderGraph(RenderGraph* graph) {
    EZ_ASSERT(graph, "Cannot operate on a null graph!");

}

void RecordRenderGraph(RenderGraph* graph) {
    EZ_ASSERT(graph, "Cannot operate on a null graph!");

}

void ClearRenderGraph(RenderGraph* graph) {
    EZ_ASSERT(graph, "Cannot operate on a null graph!");
    // TODO:
}

void DestroyRenderGraph(RenderGraph* graph) {
    EZ_ASSERT(graph, "Cannot operate on a null graph!");
    // TODO:
}
