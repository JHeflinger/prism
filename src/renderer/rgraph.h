#ifndef RGRAPH_H
#define RGRAPH_H

#include "renderer/vulkan/vstructs.h"

void RenderGraphAdd(RenderGraph* graph, const char* name, ShaderPassDetails details);

void RenderGraphNativeAdd(RenderGraph* graph, const char* name);

void CompileRenderGraph(RenderGraph* graph);

void RecordRenderGraph(RenderGraph* graph);

void DestroyRenderGraph(RenderGraph* graph);

#endif
