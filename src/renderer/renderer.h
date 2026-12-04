#ifndef RENDERER_H
#define RENDERER_H

// the scene api is split by domain - including renderer.h still brings all of it in
#include "renderer/camera.h"
#include "renderer/light.h"
#include "renderer/material.h"
#include "renderer/primitive.h"
#include "renderer/mesh.h"
#include "renderer/splat.h"
#include "renderer/deform.h"
#include "renderer/simulator.h"
#include "renderer/animation.h"

Renderer* RawRendererRef();

void SetPipelineFlags(PipelineFlags flags);

void SetViewportSlice(size_t w, size_t h);

void OverrideResolution(size_t x, size_t y);

BOOL ResizeRenderer(size_t width, size_t height);

void InitializeRenderer();

void DestroyRenderer();

void Render();

void Draw(float x, float y, float w, float h);

float RenderTime();

Vector2 RenderResolution();

RendererConfig* RenderConfig();

Geometry* RendererGeometry();

float RenderFrameTime();

void SaveViewportRender(const char* filepath);

void SaveRender(const char* filepath);

Image RenderToImage();

BOOL CaptureRender(uint8_t* rgba);

char* GPUModel();

void PollGPUCache(BOOL init);

size_t GPUHeapCount();

size_t GPUHeapUsage(size_t i);

size_t GPUHeapBudget(size_t i);

const char* GPUHeapType(size_t i);

void SubmitExternalShader(const char* location, const char* binary, size_t invocations);

ShaderBuffer* CreateExternalBuffer(const char* bindname, size_t size);

void UpdateShaderBuffer(ShaderBuffer* buffer);

void ClearScene(BOOL hard);

RendererStats GetRenderStats();

void ResetAccumulation();

size_t RenderVarianceSamples();

float RenderVariance();

float RenderNoise();

BOOL RenderConverged(float threshold);

#endif
