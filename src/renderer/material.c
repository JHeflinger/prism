#include "material.h"
#include "renderer/renderer.h"
#include "ui/panels/edit.h"
#include <core/config.h>
#include <util/logger.h>

void SubmitDefaultMaterial() {
    SurfaceMaterial dsm = { 0 };
    #define DSMSETV3(name, default) {\
    const char* n1 = "default_material_" #name "r"; \
    dsm.name[0] = CONFGET(Float, n1, default); \
    const char* n2 = "default_material_" #name "g"; \
    dsm.name[1] = CONFGET(Float, n2, default); \
    const char* n3 = "default_material_" #name "b"; \
    dsm.name[2] = CONFGET(Float, n3, default);}
    #define DSMSETF(name, default) {\
    const char* n = "default_material_" #name; \
    dsm.name = CONFGET(Float, n, default);}
    DSMSETV3(emission, 0.0f);
    DSMSETV3(ambient, 1.0f);
    DSMSETV3(diffuse, 1.0f);
    DSMSETV3(specular, 0.0f);
    DSMSETV3(absorbtion, 0.0f);
    DSMSETV3(dispersion, 0.0f);
    DSMSETV3(scattering, 0.0f);
    DSMSETF(anisotropy, 0.0f);
    DSMSETF(scale, 1.0f);
    DSMSETF(subsurface, 0.0f);
    DSMSETF(ior, 0.0f);
    DSMSETF(shiny, 10.0f);
    dsm.model = CONFGET(Int, "default_material_model", 2);
    #undef DSMSETV3
    #undef DSMSETF
    SubmitNamedMaterial(dsm, "Default");
}

MaterialID SubmitMaterial(SurfaceMaterial material) {
    Geometry* geo = RendererGeometry();
    char buf[MAX_MATERIAL_NAME_SIZE] = { 0 };
    sprintf(buf, "Material #%d", (int)geo->materials.size);
    return SubmitNamedMaterial(material, buf);
}

MaterialID SubmitNamedMaterial(SurfaceMaterial material, const char* name) {
    Geometry* geo = RendererGeometry();
    ARRLIST_SurfaceMaterial_add(&(geo->materials), material);
    char* b = EZ_ALLOC(MAX_MATERIAL_NAME_SIZE + 1, sizeof(char));
    strncpy(b, name, MAX_MATERIAL_NAME_SIZE);
    ARRLIST_DynamicString_add(&(geo->materialnames), b);
    UpdateMaterials();
    if (material.emission[0] != 0 || material.emission[1] != 0 || material.emission[2] != 0) UpdateEmissives();
    return geo->materials.size - 1;
}

char* MaterialName(MaterialID mid) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(mid < geo->materials.size, "Invalid material ID detected");
    return geo->materialnames.data[mid];
}

char** MaterialNameReference(MaterialID mid) {
    Geometry* geo = RendererGeometry();
    return &(geo->materialnames.data[mid]);
}

void ClearMaterials() {
    Geometry* geo = RendererGeometry();
    if (geo->materials.maxsize == 0) return;
    ARRLIST_SurfaceMaterial_clear(&(geo->materials));
    for (size_t i = 0; i < geo->materialnames.size; i++)
        EZ_FREE(geo->materialnames.data[i]);
    ARRLIST_DynamicString_clear(&(geo->materialnames));
    UpdateMaterials();
}

size_t NumMaterials() {
    Geometry* geo = RendererGeometry();
    return geo->materials.size;
}

SurfaceMaterial* MaterialReference(size_t index) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(index < geo->materials.size, "Invalid material index requested");
    return &(geo->materials.data[index]);
}

void UpdateMaterials() {
    Geometry* geo = RendererGeometry();
    geo->changes.update_materials = TRUE;
}

BOOL DeleteMaterial(MaterialID id) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(id < geo->materials.size, "Cannot delete a non-existant material");
    if (id == 0) {
        logerror("Cannot delete the default material");
        return FALSE;
    }
    BOOL emissive = geo->materials.data[id].emission[0] != 0 ||
        geo->materials.data[id].emission[1] != 0 ||
        geo->materials.data[id].emission[2] != 0;
    EZ_FREE(geo->materialnames.data[id]);
    ARRLIST_DynamicString_remove(&(geo->materialnames), id);
    ARRLIST_SurfaceMaterial_remove(&(geo->materials), id);
    FixDeleteEditTarget(EDIT_MATERIAL, id);
    for (size_t i = 0; i < geo->triangles.size; i++) {
        if (TriangleReference(i)->material > id) {
            TriangleReference(i)->material--;
        } else if (TriangleReference(i)->material == id) {
            TriangleReference(i)->material = 0;
            if (emissive) {
                for (size_t j = 0; j < geo->emissives.size; j++) {
                    if (geo->emissives.data[j] == i) {
                        ARRLIST_TriangleID_remove(&(geo->emissives), j);
                        break;
                    }
                }
            }
        }
    }
    UpdateTriangles();
    UpdateEmissives();
    UpdateMaterials();
    return TRUE;
}
