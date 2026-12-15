#include "primitive.h"
#include "renderer/renderer.h"
#include "renderer/rmath.h"
#include "ui/panels/edit.h"
#include <util/logger.h>

static size_t RemoveFlaggedTriangles(const uint8_t* doomed) {
    Geometry* geo = RendererGeometry();
    size_t n = geo->triangles.size;
    uint32_t* before = EZ_ALLOC(n + 1, sizeof(uint32_t));
    for (size_t i = 0; i < n; i++) before[i + 1] = before[i] + (doomed[i] ? 1 : 0);
    size_t removed = before[n];
    if (removed > 0) {
        for (size_t m = 0; m < geo->meshes.size; m++) {
            MeshDescriptor* md = &(geo->meshes.data[m]);
            BOOL empty = md->tend < md->tstart || md->tend == (TriangleID)-1;
            uint32_t tstart = md->tstart <= n ? md->tstart : (uint32_t)n;
            uint32_t newstart = md->tstart - before[tstart];
            uint32_t kept = empty ? 0 : (md->tend - md->tstart + 1) - (before[md->tend + 1] - before[md->tstart]);
            md->tstart = newstart;
            md->tend = newstart + kept - 1;
        }
        size_t w = 0;
        for (size_t r = 0; r < n; r++) {
            if (doomed[r]) continue;
            if (w != r) memcpy(&(geo->triangles.data[w]), &(geo->triangles.data[r]), sizeof(Triangle));
            w++;
        }
        geo->triangles.size = w;
    }
    EZ_FREE(before);
    return removed;
}

float* VertexReference(VertexID vertex) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(vertex < geo->vertices.size, "Vertex reference does not exist for requested index");
    return geo->vertices.data[vertex];
}

void SubmitVertex(vec3 vertex) {
    Geometry* geo = RendererGeometry();
    vec4 v = { 0 };
    glm_vec3_copy(vertex, v);
    ARRLIST_vec4_add(&(geo->vertices), v);
    glm_vec3_minv(geo->bounds.min, vertex, geo->bounds.min);
    glm_vec3_maxv(geo->bounds.max, vertex, geo->bounds.max);
    UpdateVertices();
}

void ClearVertices() {
    Geometry* geo = RendererGeometry();
    if (geo->vertices.maxsize == 0) return;
    ARRLIST_vec4_clear(&(geo->vertices));
    HASHMAP_Locks_clear(&(geo->locks));
    ARRLIST_Edge_clear(&(geo->edges));
    SETVEC3(geo->bounds.min, FLT_MAX, FLT_MAX, FLT_MAX);
    SETVEC3(geo->bounds.max, -FLT_MAX, -FLT_MAX, -FLT_MAX);
    UpdateVertices();
}

void SubmitNormal(vec3 normal) {
    Geometry* geo = RendererGeometry();
    vec4 n = { 0 };
    glm_vec3_copy(normal, n);
    ARRLIST_vec4_add(&(geo->normals), n);
    UpdateNormals();
}

float* NormalReference(VertexID normal) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(normal < geo->normals.size, "Normal reference does not exist for requested index");
    return geo->normals.data[normal];
}

void ClearNormals() {
    Geometry* geo = RendererGeometry();
    if (geo->normals.maxsize == 0) return;
    ARRLIST_vec4_clear(&(geo->normals));
    UpdateNormals();
}

void SubmitUV(vec2 uv) {
    Geometry* geo = RendererGeometry();
    ARRLIST_vec2_add(&(geo->uvs), uv);
    UpdateUVs();
}

float* UVReference(uint32_t uv) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(uv < geo->uvs.size, "UV reference does not exist for requested index");
    return geo->uvs.data[uv];
}

void ClearUVs() {
    Geometry* geo = RendererGeometry();
    if (geo->uvs.maxsize == 0) return;
    ARRLIST_vec2_clear(&(geo->uvs));
    UpdateUVs();
}

TriangleID SubmitTriangle(Triangle triangle) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(triangle.a < geo->vertices.size &&
              triangle.b < geo->vertices.size &&
              triangle.c < geo->vertices.size, "Triangle vertex does not exist");
    vec3 emission; 
    glm_vec3_copy(geo->materials.data[triangle.material].emission, emission);
    if (emission[0] != 0 || emission[1] != 0 || emission[2] != 0) {
        ARRLIST_TriangleID_add(&(geo->emissives), geo->triangles.size);
        UpdateEmissives();
    }
    TriangleID id = geo->triangles.size;
    ARRLIST_Triangle_add(&(geo->triangles), triangle);
    GlueTriangle(id);
    UpdateTriangles();
    return id;
}

void ClearTriangles() {
    Geometry* geo = RendererGeometry();
    if (geo->triangles.maxsize == 0) return;
    ARRLIST_Triangle_clear(&(geo->triangles));
    ARRLIST_TriangleID_clear(&(geo->emissives));
    ARRLIST_EmissionAlias_clear(&(geo->aliases));
    HASHMAP_EdgeGlue_clear(&(geo->glue));
    ARRLIST_Edge_clear(&(geo->edges));
    UpdateTriangles();
}

size_t NumNormals() {
    Geometry* geo = RendererGeometry();
    return geo->normals.size;
}

size_t NumUVs() {
    Geometry* geo = RendererGeometry();
    return geo->uvs.size;
}

size_t NumVertices() {
    Geometry* geo = RendererGeometry();
    return geo->vertices.size;
}

size_t NumTriangles() {
    Geometry* geo = RendererGeometry();
    return geo->triangles.size;
}

void UpdateNormals() {
    Geometry* geo = RendererGeometry();
    geo->changes.update_normals = TRUE;
}

void UpdateUVs() {
    Geometry* geo = RendererGeometry();
    geo->changes.update_uvs = TRUE;
}

void UpdateVertices() {
    Geometry* geo = RendererGeometry();
    geo->changes.update_vertices = TRUE;
    UpdateEmissives();
}

Triangle* TriangleReference(size_t index) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(index < geo->triangles.size, "Invalid triangle index requested");
    return &(geo->triangles.data[index]);
}

void UpdateTriangles() {
    Geometry* geo = RendererGeometry();
    geo->changes.update_triangles = TRUE;
}

BOOL DeleteTriangle(TriangleID id) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(id < geo->triangles.size, "Cannot delete a non-existant triangle");
    size_t md = FindMeshFromTriangle(id);
    if (md == (size_t)-1) md = 0;
    UnglueTriangle(id);
    ARRLIST_Triangle_remove(&(geo->triangles), id);
    for (size_t i = md; i < geo->meshes.size; i++) {
        MeshDescriptor* md = MeshReference(i);
        BOOL empty = md->tend < md->tstart || md->tend == (TriangleID)-1;
        if (md->tstart > id) md->tstart--;
        if (empty) md->tend = md->tstart - 1;
        else if (md->tend >= id) md->tend--;
    }
    FixDeleteEditTarget(EDIT_SINGLE_TRIANGLE, id);
    UpdateMeshes();
    UpdateTriangles();
    RefreshEmissives();
    return TRUE;
}

BOOL DeleteVertex(VertexID id) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(id < geo->vertices.size, "Cannot delete a non-existant vertex");
    uint8_t* doomed = EZ_ALLOC(geo->triangles.size > 0 ? geo->triangles.size : 1, sizeof(uint8_t));
    for (size_t t = 0; t < geo->triangles.size; t++) {
        Triangle* tri = &(geo->triangles.data[t]);
        doomed[t] = tri->a == id || tri->b == id || tri->c == id;
    }
    size_t tremoved = RemoveFlaggedTriangles(doomed);
    EZ_FREE(doomed);
    for (size_t t = 0; t < geo->triangles.size; t++) {
        Triangle* tri = &(geo->triangles.data[t]);
        if (tri->a > id) tri->a--;
        if (tri->b > id) tri->b--;
        if (tri->c > id) tri->c--;
    }
    size_t owner = (size_t)-1;
    for (size_t m = 0; m < geo->meshes.size; m++) {
        MeshDescriptor* md = &(geo->meshes.data[m]);
        BOOL empty = md->end < md->start || md->end == (VertexID)-1;
        if (!empty && md->start <= id && id <= md->end) { owner = m; break; }
    }
    uint32_t skin = (uint32_t)-1;
    if (owner != (size_t)-1) {
        MeshDescriptor* md = &(geo->meshes.data[owner]);
        size_t s = (size_t)md->skinstart + (id - md->start);
        if (md->pose != (uint32_t)-1 && s < geo->skins.size) {
            skin = (uint32_t)s;
            ARRLIST_VertexSkin_remove(&(geo->skins), s);
        }
    }
    for (size_t m = 0; m < geo->meshes.size; m++) {
        MeshDescriptor* md = &(geo->meshes.data[m]);
        if (m == owner) {
            md->end--;
        } else if (md->start > id) {
            BOOL empty = md->end < md->start || md->end == (VertexID)-1;
            md->start--;
            md->end = empty ? md->start - 1 : md->end - 1;
        }
        if (skin != (uint32_t)-1 && m != owner && md->skinstart > skin) md->skinstart--;
    }
    ARRLIST_vec4_remove(&(geo->vertices), id);
    RemoveLockRange(id, 1);
    RebuildConnectivity();
    if (tremoved > 0 && geo->emissives.size > 0) RefreshEmissives();
    EditType type;
    size_t index;
    if (tremoved > 0 && GetEditTarget(&type, &index) && type == EDIT_SINGLE_TRIANGLE) DeselectEditTarget();
    FixDeleteEditTarget(EDIT_SINGLE_VERTEX, id);
    UpdateVertices();
    UpdateTriangles();
    UpdateMeshes();
    if (skin != (uint32_t)-1) UpdateSkins();
    if (tremoved > 0) UpdateEmissives();
    return TRUE;
}

BOOL CheckAndResolveBVHUpdate(BOOL resolve) {
    BOOL needsupdate =
        RawRendererRef()->geometry.changes.update_vertices ||
        RawRendererRef()->geometry.changes.update_triangles ||
        RawRendererRef()->geometry.changes.update_meshes ||
        RawRendererRef()->geometry.changes.update_poses ||
        RawRendererRef()->geometry.changes.update_splats ||
        RawRendererRef()->geometry.changes.update_normals; // <- technically doesn't pertain to bvh, but this is more of a "update geometry"
    RawRendererRef()->geometry.changes.bvh_fullcount = RawRendererRef()->geometry.triangles.maxsize + RawRendererRef()->geometry.splats.maxsize;
    RawRendererRef()->geometry.changes.bvh_maxcount = RawRendererRef()->geometry.triangles.maxsize > RawRendererRef()->geometry.splats.maxsize ? RawRendererRef()->geometry.triangles.maxsize : RawRendererRef()->geometry.splats.maxsize;
    RawRendererRef()->geometry.changes.bvh_groups = (size_t)ceil(RawRendererRef()->geometry.changes.bvh_maxcount / (float)INVOCATION_GROUP_SIZE);
    if (resolve) {
        if (RendererCamera()->config.screenspace) {
            RawRendererRef()->geometry.changes.update_bvh = CPUSWAP_LENGTH * 2;
        } else if (needsupdate) {
            RawRendererRef()->geometry.changes.update_bvh = CPUSWAP_LENGTH;
        }
    }
    return needsupdate;
}
