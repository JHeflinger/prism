#include "splat.h"
#include "renderer/renderer.h"
#include "renderer/rmath.h"

void ClearSplats() {
    Geometry* geo = RendererGeometry();
    if (geo->splats.maxsize == 0) return;
    for (size_t i = 0; i < geo->meshes.size; i++) {
        if (!(geo->meshes.data[i].send < geo->meshes.data[i].sstart ||
            geo->meshes.data[i].send == (uint32_t)-1))
            UpdateMeshes();
        geo->meshes.data[i].sstart = 0;
        geo->meshes.data[i].send = (uint32_t)-1;
    }
    ARRLIST_GaussianSplat_clear(&(geo->splats));
    UpdateSplats();
}

size_t NumSplats() {
    Geometry* geo = RendererGeometry();
    return geo->splats.size;
}

void SubmitSplat(GaussianSplat splat) {
    Geometry* geo = RendererGeometry();
    ARRLIST_GaussianSplat_add(&(geo->splats), splat);
    UpdateSplats();
}

GaussianSplat* SplatReference(uint32_t sid) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(sid < geo->splats.size, "Splat reference does not exist for requested index");
    return &(geo->splats.data[sid]);
}

void UpdateSplats() {
    Geometry* geo = RendererGeometry();
    geo->changes.update_splats = TRUE;
}

BOOL SubmitSplatMeshDescriptor(size_t start, size_t count, const char* name) {
    Geometry* geo = RendererGeometry();
    if (count == 0 || start + count > geo->splats.size) return FALSE;
    vec3 min = { FLT_MAX, FLT_MAX, FLT_MAX };
    vec3 max = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (size_t i = start; i < start + count; i++) {
        AxisAlignedBoundingBox box = SplatBounds(&(geo->splats.data[i]));
        glm_vec3_minv(box.min, min, min);
        glm_vec3_maxv(box.max, max, max);
    }
    MeshDescriptor md = { 0 };
    md.disabled = FALSE;
    md.start = (VertexID)NumVertices();
    md.end = md.start - 1;
    md.tstart = (TriangleID)NumTriangles();
    md.tend = md.tstart - 1;
    md.skinstart = (VertexID)NumSkins();
    md.pose = (uint32_t)-1;
    md.sstart = (uint32_t)start;
    md.send = (uint32_t)(start + count - 1);
    for (int i = 0; i < 3; i++) {
        md.center[i] = (min[i] + max[i]) * 0.5f;
        md.extents[i] = (max[i] - min[i]) * 0.5f;
        md.scale[i] = 1.0f;
    }
    glm_mat4_identity(md.transform);
    SubmitMeshDescriptor(md, name);
    UpdateSplats();
    return TRUE;
}

size_t FindMeshFromSplat(uint32_t sid) {
    Geometry* geo = RendererGeometry();
    size_t lo = 0, hi = geo->meshes.size;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (geo->meshes.data[mid].sstart <= sid) lo = mid + 1;
        else hi = mid;
    }
    if (lo == 0) return (size_t)-1;
    MeshDescriptor* md = &(geo->meshes.data[lo - 1]);
    if ((md->send < md->sstart || md->send == (uint32_t)-1) || sid > md->send) return (size_t)-1;
    return lo - 1;
}
