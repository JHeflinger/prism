#include "geometry.h"
#include "renderer/renderer.h"
#include "renderer/processor.h"
#include <util/logger.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <tgpu.h>

#define GEOMETRY_KERNEL_PATH "shaders/geometry.comp.spv"
#define GEOMETRY_GROUP 256u
#define GEOMETRY_MAX_GROUPS 65535u
#define GEOMETRY_NONE 0xFFFFFFFFu

typedef enum {
    GEOM_FACES = 0,
    GEOM_VERTEX_NORMALS,
    GEOM_DISPLACE,
    GEOM_SMOOTH,
    GEOM_CORNER_NORMALS
} GeometryMode;

typedef enum {
    GB_POSITIONS = 0,
    GB_INDICES,
    GB_FACES,
    GB_VERTEX_NORMALS,
    GB_CORNER_STARTS,
    GB_CORNERS,
    GB_TWINS,
    GB_OUTPUT,
    GB_FANS,
    GB_COUNT
} GeometryBinding;

typedef struct {
    uint32_t mode;
    uint32_t count;
    uint32_t offset;
    uint32_t seed;
    float amount;
    float spatial;
    float threshold;
    float pad;
} GeometryPC;
_Static_assert(sizeof(GeometryPC) <= TGPU_PUSH_SIZE, "push constants too large");

typedef struct {
    TGPU gpu;
    TGPUKernel kernel;
    TGPUBuffer buffers[GB_COUNT];
    BOOL alive;
} GeometryGPU;

typedef struct {
    size_t mesh;
    uint32_t vcount;
    uint32_t tcount;
    vec4* positions;
    uint32_t* indices;
    uint32_t* starts;
    uint32_t* corners;
} MeshView;

typedef struct {
    uint64_t key;
    uint32_t corner;
} CornerEdge;

static GeometryGPU g_geometry = { 0 };

static const char* MeshLabel(size_t mesh) {
    return *MeshNameReference(mesh);
}

static void CloseMeshView(MeshView* m) {
    EZ_FREE(m->indices);
    EZ_FREE(m->starts);
    EZ_FREE(m->corners);
    memset(m, 0, sizeof(*m));
}

static BOOL OpenMeshView(size_t mesh, MeshView* m) {
    memset(m, 0, sizeof(*m));
    if (mesh >= NumMeshes()) return FALSE;
    MeshDescriptor* md = MeshReference(mesh);
    if (!MeshIsolated(mesh)) {
        logerror("Object \"%s\" has no triangles, or shares vertices with another object", MeshLabel(mesh));
        return FALSE;
    }
    Geometry* geo = RendererGeometry();
    m->mesh = mesh;
    m->vcount = md->end - md->start + 1;
    m->tcount = md->tend - md->tstart + 1;
    m->positions = &(geo->vertices.data[md->start]);
    m->indices = EZ_MINALLOC((size_t)m->tcount * 3, sizeof(uint32_t));
    m->starts = EZ_MINALLOC((size_t)m->vcount + 1, sizeof(uint32_t));
    m->corners = EZ_MINALLOC((size_t)m->tcount * 3, sizeof(uint32_t));
    for (uint32_t t = 0; t < m->tcount; t++) {
        Triangle* tri = &(geo->triangles.data[md->tstart + t]);
        m->indices[3 * t + 0] = tri->a - md->start;
        m->indices[3 * t + 1] = tri->b - md->start;
        m->indices[3 * t + 2] = tri->c - md->start;
    }
    for (uint32_t c = 0; c < m->tcount * 3; c++) m->starts[m->indices[c] + 1]++;
    for (uint32_t v = 0; v < m->vcount; v++) m->starts[v + 1] += m->starts[v];
    uint32_t* cursor = EZ_MINALLOC(m->vcount, sizeof(uint32_t));
    for (uint32_t c = 0; c < m->tcount * 3; c++) m->corners[m->starts[m->indices[c]] + cursor[m->indices[c]]++] = c;
    EZ_FREE(cursor);
    return TRUE;
}

static int CompareCornerEdges(const void* a, const void* b) {
    const CornerEdge* x = (const CornerEdge*)a;
    const CornerEdge* y = (const CornerEdge*)b;
    if (x->key != y->key) return x->key < y->key ? -1 : 1;
    return x->corner < y->corner ? -1 : (x->corner > y->corner);
}

static uint32_t* BuildTwins(const MeshView* m) {
    size_t n = (size_t)m->tcount * 3;
    CornerEdge* edges = EZ_MINALLOC(n, sizeof(CornerEdge));
    uint32_t* twins = EZ_MINALLOC(n, sizeof(uint32_t));
    for (size_t c = 0; c < n; c++) {
        uint32_t a = m->indices[c];
        uint32_t b = m->indices[c - c % 3 + (c % 3 + 1) % 3];
        edges[c].key = ((uint64_t)(a < b ? a : b) << 32) | (uint64_t)(a < b ? b : a);
        edges[c].corner = (uint32_t)c;
        twins[c] = GEOMETRY_NONE;
    }
    qsort(edges, n, sizeof(CornerEdge), CompareCornerEdges);
    for (size_t i = 0; i < n;) {
        size_t j = i;
        while (j < n && edges[j].key == edges[i].key) j++;
        uint32_t c0 = edges[i].corner;
        uint32_t c1 = edges[i + 1 < n ? i + 1 : i].corner;
        if (j - i == 2 && m->indices[c0] != m->indices[c1]) {
            twins[c0] = c1;
            twins[c1] = c0;
        }
        i = j;
    }
    EZ_FREE(edges);
    return twins;
}

void CleanGeometryOperations() {
    if (!g_geometry.alive) return;
    for (uint32_t b = 0; b < GB_COUNT; b++) tgpu_buffer_destroy(&g_geometry.gpu, &g_geometry.buffers[b]);
    tgpu_kernel_destroy(&g_geometry.gpu, &g_geometry.kernel);
    tgpu_destroy(&g_geometry.gpu);
    memset(&g_geometry, 0, sizeof(g_geometry));
}

static BOOL GeometryBuffer(uint32_t binding, size_t bytes) {
    TGPUBuffer* b = &g_geometry.buffers[binding];
    if (bytes < 16) bytes = 16;
    if (b->buffer && b->size >= bytes) return TRUE;
    tgpu_buffer_destroy(&g_geometry.gpu, b);
    if (tgpu_buffer_create(&g_geometry.gpu, b, bytes)) {
        logerror("Out of GPU memory for mesh operations (%zu bytes)", bytes);
        return FALSE;
    }
    tgpu_bind(&g_geometry.gpu, binding, b);
    return TRUE;
}

static BOOL GeometryUpload(uint32_t binding, const void* data, size_t bytes) {
    if (!GeometryBuffer(binding, bytes)) return FALSE;
    if (bytes > 0 && tgpu_upload(&g_geometry.gpu, &g_geometry.buffers[binding], 0, data, bytes)) {
        logerror("GPU upload failed during a mesh operation");
        return FALSE;
    }
    return TRUE;
}

static BOOL GeometryDownload(uint32_t binding, void* data, size_t bytes) {
    if (bytes > 0 && tgpu_download(&g_geometry.gpu, &g_geometry.buffers[binding], 0, data, bytes)) {
        logerror("GPU download failed during a mesh operation");
        return FALSE;
    }
    return TRUE;
}

static BOOL GeometryReady() {
    if (g_geometry.alive) return TRUE;
    if (tgpu_create(&g_geometry.gpu, -1, 0) != 0) {
        logerror("Unable to create a compute context for mesh operations");
        return FALSE;
    }
    if (tgpu_kernel_create(&g_geometry.gpu, &g_geometry.kernel, GEOMETRY_KERNEL_PATH) != 0) {
        logerror("Unable to load %s", GEOMETRY_KERNEL_PATH);
        tgpu_destroy(&g_geometry.gpu);
        return FALSE;
    }
    g_geometry.alive = TRUE;
    for (uint32_t b = 0; b < GB_COUNT; b++) {
        if (!GeometryBuffer(b, 16)) {
            CleanGeometryOperations();
            return FALSE;
        }
    }
    return TRUE;
}

static BOOL UploadMeshView(const MeshView* m) {
    return GeometryUpload(GB_POSITIONS, m->positions, (size_t)m->vcount * sizeof(vec4)) &&
        GeometryUpload(GB_INDICES, m->indices, (size_t)m->tcount * 3 * sizeof(uint32_t)) &&
        GeometryUpload(GB_CORNER_STARTS, m->starts, ((size_t)m->vcount + 1) * sizeof(uint32_t)) &&
        GeometryUpload(GB_CORNERS, m->corners, (size_t)m->tcount * 3 * sizeof(uint32_t)) &&
        GeometryBuffer(GB_FACES, (size_t)m->tcount * sizeof(vec4)) &&
        GeometryBuffer(GB_VERTEX_NORMALS, (size_t)m->vcount * sizeof(vec4));
}

static void RecordKernel(GeometryPC pc, uint32_t count) {
    uint32_t chunk = GEOMETRY_GROUP * GEOMETRY_MAX_GROUPS;
    for (uint32_t offset = 0; offset < count; offset += chunk) {
        pc.offset = offset;
        pc.count = count - offset < chunk ? count - offset : chunk;
        tgpu_dispatch(&g_geometry.gpu, &g_geometry.kernel, (pc.count + GEOMETRY_GROUP - 1u) / GEOMETRY_GROUP, 1, 1, &pc, sizeof(pc));
    }
}

static void RecordVertexNormals(const MeshView* m) {
    RecordKernel((GeometryPC){ .mode = GEOM_FACES }, m->tcount);
    RecordKernel((GeometryPC){ .mode = GEOM_VERTEX_NORMALS }, m->vcount);
}

static BOOL SubmitKernels() {
    if (tgpu_submit(&g_geometry.gpu)) {
        logerror("GPU submission failed during a mesh operation");
        return FALSE;
    }
    return TRUE;
}

static float AverageEdgeLength(const MeshView* m) {
    double total = 0.0;
    for (uint32_t c = 0; c < m->tcount * 3; c++)
        total += glm_vec3_distance(m->positions[m->indices[c]], m->positions[m->indices[c - c % 3 + (c % 3 + 1) % 3]]);
    return m->tcount > 0 ? (float)(total / (3.0 * m->tcount)) : 0.0f;
}

static void PositionsChanged(size_t mesh) {
    UpdateVertices();
    UpdateMeshBounds(mesh);
    BOOL normals = FALSE;
    MeshDescriptor* md = MeshReference(mesh);
    for (TriangleID t = md->tstart; t <= md->tend && !normals; t++) normals = TriangleReference(t)->an != (uint32_t)-1;
    if (normals) loginfo("Object \"%s\" keeps its old normals - smooth or flatten them again to match the new shape", MeshLabel(mesh));
}

BOOL MeshDisplace(size_t mesh, float amount) {
    MeshView m;
    if (!OpenMeshView(mesh, &m)) return FALSE;
    double start = GetTime();
    BOOL ok = GeometryReady() && UploadMeshView(&m) && GeometryBuffer(GB_OUTPUT, (size_t)m.vcount * sizeof(vec4));
    if (ok) {
        tgpu_begin(&g_geometry.gpu);
        RecordVertexNormals(&m);
        RecordKernel((GeometryPC){ .mode = GEOM_DISPLACE, .seed = (uint32_t)rand(), .amount = amount }, m.vcount);
        ok = SubmitKernels() && GeometryDownload(GB_OUTPUT, m.positions, (size_t)m.vcount * sizeof(vec4));
    }
    if (ok) {
        PositionsChanged(mesh);
        loginfo("Displaced \"%s\" (%u vertices) in %.1f ms", MeshLabel(mesh), m.vcount, (GetTime() - start) * 1000.0);
    }
    CloseMeshView(&m);
    return ok;
}

BOOL MeshSmoothen(size_t mesh, float smoothing, uint32_t iterations) {
    MeshView m;
    if (!OpenMeshView(mesh, &m)) return FALSE;
    double start = GetTime();
    float spatial = 2.0f * AverageEdgeLength(&m);
    BOOL ok = GeometryReady() && UploadMeshView(&m) && GeometryBuffer(GB_OUTPUT, (size_t)m.vcount * sizeof(vec4));
    if (ok) {
        tgpu_begin(&g_geometry.gpu);
        for (uint32_t i = 0; i < iterations; i++) {
            RecordVertexNormals(&m);
            RecordKernel((GeometryPC){ .mode = GEOM_SMOOTH, .amount = smoothing, .spatial = spatial }, m.vcount);
            tgpu_copy(&g_geometry.gpu, &g_geometry.buffers[GB_OUTPUT], &g_geometry.buffers[GB_POSITIONS], (VkDeviceSize)m.vcount * sizeof(vec4));
        }
        ok = SubmitKernels() && GeometryDownload(GB_POSITIONS, m.positions, (size_t)m.vcount * sizeof(vec4));
    }
    if (ok) {
        PositionsChanged(mesh);
        loginfo("Smoothened \"%s\" (%u vertices, %u passes) in %.1f ms", MeshLabel(mesh), m.vcount, iterations, (GetTime() - start) * 1000.0);
    }
    CloseMeshView(&m);
    return ok;
}

BOOL MeshSmoothNormals(size_t mesh, float angle) {
    MeshView m;
    if (!OpenMeshView(mesh, &m)) return FALSE;
    double start = GetTime();
    size_t ncorners = (size_t)m.tcount * 3;
    uint32_t* twins = BuildTwins(&m);
    float threshold = angle >= 180.0f ? -2.0f : cosf(glm_rad(angle < 0.0f ? 0.0f : angle));
    BOOL ok = GeometryReady() && UploadMeshView(&m) &&
        GeometryUpload(GB_TWINS, twins, ncorners * sizeof(uint32_t)) &&
        GeometryBuffer(GB_OUTPUT, ncorners * sizeof(vec4)) &&
        GeometryBuffer(GB_FANS, ncorners * sizeof(uint32_t));
    EZ_FREE(twins);
    vec4* corner_normals = EZ_MINALLOC(ncorners, sizeof(vec4));
    uint32_t* fans = EZ_MINALLOC(ncorners, sizeof(uint32_t));
    if (ok) {
        tgpu_begin(&g_geometry.gpu);
        RecordKernel((GeometryPC){ .mode = GEOM_FACES }, m.tcount);
        RecordKernel((GeometryPC){ .mode = GEOM_CORNER_NORMALS, .threshold = threshold }, (uint32_t)ncorners);
        ok = SubmitKernels() &&
            GeometryDownload(GB_OUTPUT, corner_normals, ncorners * sizeof(vec4)) &&
            GeometryDownload(GB_FANS, fans, ncorners * sizeof(uint32_t));
    }
    if (ok) {
        // every corner of a smooth fan computed the same normal, so the fan stores it once (under its smallest corner)
        uint32_t* slots = EZ_MINALLOC(ncorners, sizeof(uint32_t));
        vec3* normals = EZ_MINALLOC(ncorners, sizeof(vec3));
        size_t count = 0;
        for (size_t c = 0; c < ncorners; c++) {
            if (fans[c] >= c) {
                slots[c] = (uint32_t)count;
                glm_vec3_copy(corner_normals[c], normals[count++]);
            } else {
                slots[c] = slots[fans[c]];
            }
        }
        ok = ReplaceMeshNormals(mesh, (const vec3*)normals, count, slots);
        if (ok && !RenderConfig()->normals) {
            RenderConfig()->normals = TRUE;
            loginfo("Turned on smooth normals for the current camera so the new normals show");
        }
        if (ok) loginfo("Smoothed the normals of \"%s\" at %.1f degrees: %zu normals for %zu corners in %.1f ms",
            MeshLabel(mesh), angle, count, ncorners, (GetTime() - start) * 1000.0);
        EZ_FREE(slots);
        EZ_FREE(normals);
    }
    EZ_FREE(corner_normals);
    EZ_FREE(fans);
    CloseMeshView(&m);
    return ok;
}

BOOL MeshFlatNormals(size_t mesh) {
    if (mesh >= NumMeshes() || !ReplaceMeshNormals(mesh, NULL, 0, NULL)) return FALSE;
    loginfo("Flattened the normals of \"%s\"", MeshLabel(mesh));
    return TRUE;
}

typedef enum {
    MANIFOLD_SUBDIVIDE = 0,
    MANIFOLD_SIMPLIFY,
    MANIFOLD_REMESH
} ManifoldOperation;

static BOOL RunManifoldOperation(size_t mesh, ManifoldOperation op, size_t faces, float nudge) {
    static const char* names[] = { "Subdivided", "Simplified", "Remeshed" };
    if (mesh >= NumMeshes()) return FALSE;
    MeshDescriptor* md = MeshReference(mesh);
    if (md->pose != (uint32_t)-1) {
        logerror("Object \"%s\" is rigged - changing its topology would invalidate the skin", MeshLabel(mesh));
        return FALSE;
    }
    if (!MeshIsolated(mesh)) {
        logerror("Object \"%s\" has no triangles, or shares vertices with another object", MeshLabel(mesh));
        return FALSE;
    }
    double start = GetTime();
    Geometry* geo = RendererGeometry();
    ARRLIST_vec4 vertices = { 0 };
    ARRLIST_vec4 unused = { 0 };
    ARRLIST_Triangle triangles = { 0 };
    for (VertexID v = md->start; v <= md->end; v++) ARRLIST_vec4_add(&vertices, geo->vertices.data[v]);
    BOOL attributes = FALSE;
    for (TriangleID t = md->tstart; t <= md->tend; t++) {
        Triangle tri = geo->triangles.data[t];
        attributes |= tri.an != (uint32_t)-1 || tri.at != NO_UV;
        tri.a -= md->start;
        tri.b -= md->start;
        tri.c -= md->start;
        ARRLIST_Triangle_add(&triangles, tri);
    }
    size_t before = triangles.size;
    ManifoldMesh manifold = GenerateManifoldMesh(vertices, unused, triangles);
    BOOL ok = IsManifoldValid(&manifold);
    if (!ok) {
        logerror("Object \"%s\" is not a closed manifold mesh", MeshLabel(mesh));
    } else {
        if (op == MANIFOLD_SUBDIVIDE) SerialSubdivide(&manifold);
        else if (op == MANIFOLD_SIMPLIFY) SerialSimplify(&manifold, (faces + 1) / 2); // a collapse removes two faces
        else SerialRemesh(&manifold, nudge);
        ManifoldToMesh(&manifold, &vertices, &triangles);
        ok = ReplaceMeshGeometry(mesh, vertices.data, vertices.size, triangles.data, triangles.size);
    }
    if (ok) {
        loginfo("%s \"%s\": %zu -> %zu triangles in %.1f ms", names[op], MeshLabel(mesh), before, triangles.size, (GetTime() - start) * 1000.0);
        if (attributes) logwarn("The normals and UVs of \"%s\" were dropped with its old topology", MeshLabel(mesh));
    }
    CleanManifoldMesh(&manifold);
    ARRLIST_vec4_clear(&vertices);
    ARRLIST_Triangle_clear(&triangles);
    return ok;
}

BOOL MeshSubdivide(size_t mesh) {
    return RunManifoldOperation(mesh, MANIFOLD_SUBDIVIDE, 0, 0.0f);
}

BOOL MeshSimplify(size_t mesh, size_t faces) {
    if (mesh >= NumMeshes()) return FALSE;
    MeshDescriptor* md = MeshReference(mesh);
    size_t tcount = md->tend < md->tstart || md->tend == (TriangleID)-1 ? 0 : (size_t)md->tend - md->tstart + 1;
    if (faces == 0) return TRUE;
    if (tcount < 4 || faces > tcount - 4) {
        logerror("Object \"%s\" only has %zu triangles - it can lose at most %zu", MeshLabel(mesh), tcount, tcount >= 4 ? tcount - 4 : 0);
        return FALSE;
    }
    return RunManifoldOperation(mesh, MANIFOLD_SIMPLIFY, faces, 0.0f);
}

BOOL MeshRemesh(size_t mesh, float nudge) {
    return RunManifoldOperation(mesh, MANIFOLD_REMESH, 0, nudge);
}
