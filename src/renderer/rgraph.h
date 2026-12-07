#ifndef RGRAPH_H
#define RGRAPH_H

#include <easyobjects.h>
#include <stddef.h>

typedef struct {
    size_t invocations;
} ShaderPassDetails;

typedef struct {
    ShaderPassDetails details;
    size_t handle;
} ShaderPass;
DECLARE_ARRLIST(ShaderPass);

typedef struct {
    ARRLIST_ShaderPass shaders;
} ShaderBatch;
DECLARE_ARRLIST(ShaderBatch);

typedef struct {
    ARRLIST_ShaderPass serial;
    ARRLIST_ShaderBatch batches;
} RenderGraph;

void RenderGraphAdd(RenderGraph* graph, const char* name, ShaderPassDetails details);

void RenderGraphNativeAdd(RenderGraph* graph, const char* name);

void CompileRenderGraph(RenderGraph* graph);

void RecordRenderGraph(RenderGraph* graph);

void ClearRenderGraph(RenderGraph* graph);

void DestroyRenderGraph(RenderGraph* graph);

#endif
