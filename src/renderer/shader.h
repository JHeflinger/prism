#ifndef SHADER_H
#define SHADER_H

#include "renderer/vulkan/vstructs.h"

void RegisterShader(const char* name, const char* srcpath, const char* compiledpath);

void RegisterNativeShader(const char* name);

BOOL IsShaderRegistered(const char* name);

size_t ShaderHandle(const char* name);

VulkanShader* ShaderRef(size_t handle);

VulkanShader* FindShaderRef(const char* name);

void UnregisterShaders();

#endif
