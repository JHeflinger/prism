#include "light.h"
#include "renderer/renderer.h"
#include "renderer/rmath.h"
#include "ui/panels/edit.h"
#include <util/logger.h>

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

void RecreateEmissives() {
    Renderer* r = RawRendererRef();
    if (r->geometry.changes.refresh_emissives) {
        r->geometry.changes.refresh_emissives = FALSE;
        ARRLIST_TriangleID_wipe(&(r->geometry.emissives));
        for (size_t i = 0; i < r->geometry.triangles.size; i++)
            if (MaterialReference(TriangleReference(i)->material)->emission[0] != 0.0f ||
                MaterialReference(TriangleReference(i)->material)->emission[1] != 0.0f ||
                MaterialReference(TriangleReference(i)->material)->emission[2] != 0.0f)
                ARRLIST_TriangleID_add(&(r->geometry.emissives), i);
        UpdateEmissives();
    }
    if (r->geometry.changes.update_emissives) {
        ARRLIST_EmissionAlias_wipe(&(r->geometry.aliases));
        float total = 0.0f;
        size_t ns = 0;
        size_t nl = 0;
        float* areas = EZ_ALLOC(r->geometry.emissives.size, sizeof(float));
        float* q = EZ_ALLOC(r->geometry.emissives.size, sizeof(float));
        size_t* small = EZ_ALLOC(r->geometry.emissives.size, sizeof(size_t));
        size_t* large = EZ_ALLOC(r->geometry.emissives.size, sizeof(size_t));
        for (size_t i = 0; i < r->geometry.emissives.size; i++) {
            Triangle* triangle = TriangleReference(r->geometry.emissives.data[i]);
            mat4 transform = { 0 };
            if (!FindTriangleTransform(r->geometry.emissives.data[i], transform)) continue;
            float area = Luminance(r->geometry.materials.data[triangle->material].emission) * TriangleTransformedArea(VertexReference(triangle->a), VertexReference(triangle->b), VertexReference(triangle->c), transform);
            total += area;
            areas[i] = area;
        }
        for (size_t i = 0; i < r->geometry.emissives.size; i++) {
            EmissionAlias alias = { 0 };
            alias.pmf = areas[i] / total;
            q[i] = alias.pmf * (float)(r->geometry.emissives.size);
            if (q[i] < 1.0f) small[ns++] = i;
            else large[nl++] = i;
            ARRLIST_EmissionAlias_add(&(r->geometry.aliases), alias);
        }
        while (ns && nl) {
            size_t s = small[--ns];
            size_t l = large[nl - 1];
            r->geometry.aliases.data[s].probability = q[s];
            r->geometry.aliases.data[s].alias = (uint32_t)l;
            q[l] -= 1.0f - q[s];
            if (q[l] < 1.0f) {
                nl--;
                small[ns++] = l;
            }
        }
        while (nl) {
            size_t l = large[--nl];
            r->geometry.aliases.data[l].probability = 1.0f;
            r->geometry.aliases.data[l].alias = (uint32_t)l;
        }
        while (ns) {
            size_t s = small[--ns];
            r->geometry.aliases.data[s].probability = 1.0f;
            r->geometry.aliases.data[s].alias = (uint32_t)s;
        }
        EZ_FREE(areas);
        EZ_FREE(q);
        EZ_FREE(small);
        EZ_FREE(large);
    }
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
