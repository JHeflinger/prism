#ifndef SHADER_H
#define SHADER_H

#include <easybool.h>
#include <stddef.h>

void RegisterShader(const char* name, const char* srcpath, const char* compiledpath);

void RegisterNativeShader(const char* name);

BOOL IsShaderRegistered(const char* name);

size_t ShaderHandle(const char* name);

void UnregisterShaders();

#endif
