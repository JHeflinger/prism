#include "light.h"
#include "renderer/renderer.h"
#include "ui/panels/edit.h"
#include <util/logger.h>

LightID SubmitLight(SceneLight light) {
    Geometry* geo = RendererGeometry();
    char buf[MAX_LIGHT_NAME_SIZE] = { 0 };
    sprintf(buf, "Light #%d", (int)geo->lights.size);
    return SubmitNamedLight(light, buf);
}

LightID SubmitNamedLight(SceneLight light, const char* name) {
    Geometry* geo = RendererGeometry();
    if (light.direction[0] != 0 || light.direction[1] != 0 || light.direction[2] != 0)
        glm_vec3_normalize(light.direction);
    ARRLIST_SceneLight_add(&(geo->lights), light);
    char* b = EZ_ALLOC(MAX_LIGHT_NAME_SIZE + 1, sizeof(char));
    strncpy(b, name, MAX_LIGHT_NAME_SIZE);
    ARRLIST_DynamicString_add(&(geo->lightnames), b);
    UpdateLights();
    return geo->lights.size - 1;
}

char* LightName(LightID lid) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(lid < geo->lights.size, "Invalid light ID detected");
    return geo->lightnames.data[lid];
}

char** LightNameReference(LightID lid) { 
    Geometry* geo = RendererGeometry();
    return &(geo->lightnames.data[lid]);
}

void ClearLights() {
    Geometry* geo = RendererGeometry();
    ARRLIST_SceneLight_clear(&(geo->lights));
    for (size_t i = 0; i < geo->lightnames.size; i++)
        EZ_FREE(geo->lightnames.data[i]);
    ARRLIST_DynamicString_clear(&(geo->lightnames));
    UpdateLights();
}

size_t NumEmissives() {
    Geometry* geo = RendererGeometry();
    return geo->emissives.size;
}

size_t NumLights() {
    Geometry* geo = RendererGeometry();
    return geo->lights.size;
}

SceneLight* LightReference(size_t index) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(index < geo->lights.size, "Invalid light index requested");
    return &(geo->lights.data[index]);
}

void UpdateLights() {
    Geometry* geo = RendererGeometry();
    geo->changes.update_lights = TRUE;
}

void UpdateEmissives() {
    Geometry* geo = RendererGeometry();
    geo->changes.update_emissives = TRUE;
}

void RefreshEmissives() {
    Geometry* geo = RendererGeometry();
    geo->changes.refresh_emissives = TRUE;
}

BOOL DeleteLight(LightID id) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(id < geo->lights.size, "Cannot delete a non-existant light");
    EZ_FREE(geo->lightnames.data[id]);
    ARRLIST_DynamicString_remove(&(geo->lightnames), id);
    ARRLIST_SceneLight_remove(&(geo->lights), id);
    FixDeleteEditTarget(EDIT_LIGHT, id);
    UpdateLights();
    return TRUE;
}
