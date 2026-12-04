#ifndef LIGHT_H
#define LIGHT_H

#include "renderer/vulkan/vstructs.h"

// scene lights and the emissive triangle list that lets emissive surfaces act as lights

LightID SubmitNamedLight(SceneLight light, const char* name);

char* LightName(LightID lid);

char** LightNameReference(LightID lid);

void ClearLights();

size_t NumEmissives();

size_t NumLights();

SceneLight* LightReference(size_t index);

void UpdateLights();

void UpdateEmissives();

void RefreshEmissives();

BOOL DeleteLight(LightID id);

#endif
