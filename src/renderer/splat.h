#ifndef SPLAT_H
#define SPLAT_H

#include "renderer/vulkan/vstructs.h"

void ClearSplats();

size_t NumSplats();

void SubmitSplat(GaussianSplat splat);

GaussianSplat* SplatReference(uint32_t sid);

void UpdateSplats();

BOOL SubmitSplatMeshDescriptor(size_t start, size_t count, const char* name);

size_t FindMeshFromSplat(uint32_t sid);

#endif
