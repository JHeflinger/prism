#ifndef MATERIAL_H
#define MATERIAL_H

#include "renderer/vulkan/vstructs.h"

MaterialID SubmitMaterial(SurfaceMaterial material);

MaterialID SubmitNamedMaterial(SurfaceMaterial material, const char* name);

void SubmitDefaultMaterial();

char* MaterialName(MaterialID mid);

char** MaterialNameReference(MaterialID mid);

void ClearMaterials();

size_t NumMaterials();

SurfaceMaterial* MaterialReference(size_t index);

void UpdateMaterials();

BOOL DeleteMaterial(MaterialID id);

#endif
