#ifndef VSHADERS_H
#define VSHADERS_H

#include "renderer/vulkan/vstructs.h"

VulkanShader* GenerateShader(const char* readfile, const char* sourcefile); // TODO: this needs to be static and unused by others

void RegisterShader(const char* name, const char* srcpath, const char* compiledpath);

void RegisterNativeShader(const char* name);

BOOL IsShaderRegistered(const char* name);

size_t ShaderHandle(const char* name);

VulkanShader* ShaderRef(size_t handle);

VulkanShader* FindShaderRef(const char* name);

void UnregisterShaders();

BOOL FindAndRefreshShader(const char* name);

void RefreshShader(size_t handle);

void RefreshAllShaders();

#endif
