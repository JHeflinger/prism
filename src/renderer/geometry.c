#include "geometry.h"
#include "renderer/renderer.h"
#include "renderer/rmath.h"
#include <util/logger.h>
#include <easyhash.h>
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

typedef enum {
    MANIFOLD_SUBDIVIDE = 0,
    MANIFOLD_SIMPLIFY,
    MANIFOLD_REMESH
} ManifoldOperation;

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

typedef struct {
    uint32_t v1;
    uint32_t v2;
} IndexPair;

typedef struct {
    vec3 position;
    uint32_t index;
} WeldKey;

typedef struct {
    mat4 Q;
} QuadricError;

typedef struct {
    uint32_t edge;
    vec3 position;
} CollapseTarget;

static uint64_t hash_indexpair(IndexPair ip) {
    return ez_hash_uint64_t(((uint64_t)ip.v1 << 32) | ip.v2);
}

DECLARE_HASHMAP(IndexPair, uint32_t, Edge);
IMPL_HASHMAP(IndexPair, uint32_t, Edge, hash_indexpair);
DECLARE_ARRLIST(QuadricError);
IMPL_ARRLIST(QuadricError);
DECLARE_PQUEUE(CollapseTarget);
IMPL_PQUEUE(CollapseTarget);
DECLARE_ARRLIST(PQPAIR_CollapseTarget);
IMPL_ARRLIST(PQPAIR_CollapseTarget);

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

static size_t VertexDegree(ManifoldMesh* manifold, uint32_t vertex) {
    uint32_t start = manifold->vertices.data[vertex].halfedge;
    uint32_t curr = start;
    size_t degree = 0;
    do {
        degree++;
        curr = manifold->halfedges.data[manifold->halfedges.data[curr].twin].next;
    } while (curr != start);
    return degree;
}

static BOOL IsValidCollapse(ManifoldMesh* manifold, uint32_t edge) {
    uint32_t he = manifold->edges.data[edge].halfedge;
    if (he == (uint32_t)-1) return FALSE;
    uint32_t v1 = manifold->halfedges.data[he].vertex;
    uint32_t v2 = manifold->halfedges.data[manifold->halfedges.data[he].twin].vertex;
    uint32_t start = manifold->vertices.data[v1].halfedge;
    uint32_t curr = start;
    uint32_t numtouches = 0;
    do {
        uint32_t twin = manifold->halfedges.data[curr].twin;
        uint32_t vert = manifold->halfedges.data[twin].vertex;
        uint32_t degree = 0;
        uint32_t start2 = manifold->vertices.data[vert].halfedge;
        uint32_t curr2 = start2;
        BOOL touches = FALSE;
        do {
            degree++;
            uint32_t twin2 = manifold->halfedges.data[curr2].twin;
            uint32_t vert2 = manifold->halfedges.data[twin2].vertex;
            if (vert2 == v2) touches = TRUE;
            curr2 = manifold->halfedges.data[twin2].next;
        } while (curr2 != start2);
        if (touches && degree == 3) {
            return FALSE;
        }
        if (touches) numtouches++;
        curr = manifold->halfedges.data[twin].next;
        if (curr == start) break;
    } while (curr != start);
    return numtouches <= 2;
}

static int CompareWeldKeys(const void* a, const void* b) {
    const WeldKey* x = (const WeldKey*)a;
    const WeldKey* y = (const WeldKey*)b;
    for (int k = 0; k < 3; k++)
        if (x->position[k] != y->position[k]) return x->position[k] < y->position[k] ? -1 : 1;
    return x->index < y->index ? -1 : (x->index > y->index);
}

static void PrepareManifoldInput(ARRLIST_vec4* vertices, ARRLIST_Triangle* triangles, size_t* welded, size_t* degenerate, size_t* unused) {
    size_t n = vertices->size;
    WeldKey* keys = EZ_MINALLOC(n > 0 ? n : 1, sizeof(WeldKey));
    uint32_t* canon = EZ_MINALLOC(n > 0 ? n : 1, sizeof(uint32_t));
    uint32_t* remap = EZ_MINALLOC(n > 0 ? n : 1, sizeof(uint32_t));
    for (size_t v = 0; v < n; v++) {
        glm_vec3_copy(vertices->data[v], keys[v].position);
        keys[v].index = (uint32_t)v;
        remap[v] = (uint32_t)-1;
    }
    qsort(keys, n, sizeof(WeldKey), CompareWeldKeys);
    *welded = 0;
    for (size_t i = 0; i < n; i++) {
        BOOL same = i > 0 && glm_vec3_eqv(keys[i].position, keys[i - 1].position);
        canon[keys[i].index] = same ? canon[keys[i - 1].index] : keys[i].index; // the lowest index of equal positions
        if (same) (*welded)++;
    }
    size_t kept = 0;
    *degenerate = 0;
    for (size_t t = 0; t < triangles->size; t++) {
        Triangle tri = triangles->data[t];
        tri.a = canon[tri.a];
        tri.b = canon[tri.b];
        tri.c = canon[tri.c];
        if (tri.a == tri.b || tri.b == tri.c || tri.a == tri.c) {
            (*degenerate)++;
            continue;
        }
        remap[tri.a] = remap[tri.b] = remap[tri.c] = 0;
        triangles->data[kept++] = tri;
    }
    triangles->size = kept;
    size_t used = 0;
    for (size_t v = 0; v < n; v++) {
        if (remap[v] == (uint32_t)-1) continue;
        remap[v] = (uint32_t)used;
        glm_vec4_ucopy(vertices->data[v], vertices->data[used++]); // arraylist storage is not 16 byte aligned
    }
    *unused = n - *welded - used;
    vertices->size = used;
    for (size_t t = 0; t < triangles->size; t++) {
        triangles->data[t].a = remap[triangles->data[t].a];
        triangles->data[t].b = remap[triangles->data[t].b];
        triangles->data[t].c = remap[triangles->data[t].c];
    }
    EZ_FREE(keys);
    EZ_FREE(canon);
    EZ_FREE(remap);
}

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
    size_t welded, degenerate, dropped;
    PrepareManifoldInput(&vertices, &triangles, &welded, &degenerate, &dropped);
    if (welded + degenerate + dropped > 0)
        loginfo("Prepared \"%s\": welded %zu seam vertices, dropped %zu degenerate triangles and %zu unused vertices",
            MeshLabel(mesh), welded, degenerate, dropped);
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

void CleanManifoldMesh(ManifoldMesh* manifold) {
    ARRLIST_ManifoldVertex_clear(&(manifold->vertices));
    ARRLIST_ManifoldEdge_clear(&(manifold->edges));
    ARRLIST_ManifoldFace_clear(&(manifold->faces));
    ARRLIST_ManifoldHalfEdge_clear(&(manifold->halfedges));
}

ManifoldMesh GenerateManifoldMesh(const ARRLIST_vec4 vertices, const ARRLIST_vec4 normals, const ARRLIST_Triangle triangles) {
    ManifoldMesh mesh = { 0 };

    // step 1: allocate/initialize
    ARRLIST_ManifoldFace_zero(&mesh.faces, triangles.size);
    ARRLIST_ManifoldHalfEdge_zero(&mesh.halfedges, triangles.size*3);
    ARRLIST_ManifoldVertex_zero(&mesh.vertices, vertices.size);

    // step 2: create faces and halfedges and vertices
    for (size_t i = 0; i < triangles.size; i++) {
        uint32_t base = i * 3;
        mesh.faces.data[i].halfedge = base;
        mesh.faces.data[i].material = triangles.data[i].material;
        mesh.halfedges.data[base + 0].twin = (uint32_t)-1;
        mesh.halfedges.data[base + 1].twin = (uint32_t)-1;
        mesh.halfedges.data[base + 2].twin = (uint32_t)-1;
        mesh.halfedges.data[base + 0].face = i;
        mesh.halfedges.data[base + 1].face = i;
        mesh.halfedges.data[base + 2].face = i;
        mesh.halfedges.data[base + 0].next = base + 1;
        mesh.halfedges.data[base + 1].next = base + 2;
        mesh.halfedges.data[base + 2].next = base + 0;
        uint32_t av = triangles.data[i].a;
        uint32_t bv = triangles.data[i].b;
        uint32_t cv = triangles.data[i].c;
        mesh.halfedges.data[base + 0].vertex = av;
        mesh.halfedges.data[base + 1].vertex = bv;
        mesh.halfedges.data[base + 2].vertex = cv;
        mesh.vertices.data[av].halfedge = base + 0;
        mesh.vertices.data[bv].halfedge = base + 1;
        mesh.vertices.data[cv].halfedge = base + 2;
        vec3 e1, e2, normal;
        glm_vec3_sub(vertices.data[bv], vertices.data[av], e1);
        glm_vec3_sub(vertices.data[cv], vertices.data[av], e2);
        glm_vec3_cross(e1, e2, normal);
        glm_vec3_normalize(normal);
        glm_vec3_add(normal, mesh.vertices.data[av].normal, mesh.vertices.data[av].normal);
        glm_vec3_add(normal, mesh.vertices.data[bv].normal, mesh.vertices.data[bv].normal);
        glm_vec3_add(normal, mesh.vertices.data[cv].normal, mesh.vertices.data[cv].normal);
    }

    // step 3: normalize and set vertex positions
    for (size_t i = 0; i < vertices.size; i++) {
        glm_vec3_copy(vertices.data[i], mesh.vertices.data[i].position);
        glm_vec3_normalize(mesh.vertices.data[i].normal);
    }

    // step 4: calculate edges and twins
    HASHMAP_Edge map = { 0 };
    size_t duplicates = 0;
    for (size_t i = 0; i < triangles.size*3; i++) {
        IndexPair ip = { mesh.halfedges.data[i].vertex, mesh.halfedges.data[mesh.halfedges.data[i].next].vertex };
        if (HASHMAP_Edge_has(&map, ip)) duplicates++;
        else HASHMAP_Edge_set(&map, ip, i);
    }
    if (duplicates > 0) logerror("%zu halfedges repeat an edge in the same direction - the mesh is not manifold or not consistently wound", duplicates);
    for (size_t i = 0; i < triangles.size*3; i++) {
        IndexPair ip = { mesh.halfedges.data[i].vertex, mesh.halfedges.data[mesh.halfedges.data[i].next].vertex };
        IndexPair rev = { ip.v2, ip.v1 };
        if (ip.v1 == ip.v2 || HASHMAP_Edge_get(&map, ip) != i || !HASHMAP_Edge_has(&map, rev)) continue;
        mesh.halfedges.data[i].twin = HASHMAP_Edge_get(&map, rev);
    }
    size_t nedges = 0;
    for (size_t i = 0; i < triangles.size*3; i++) {
        uint32_t twin = mesh.halfedges.data[i].twin;
        if (twin == (uint32_t)-1 || twin < i) nedges++;
    }
    ARRLIST_ManifoldEdge_zero(&mesh.edges, nedges);
    size_t edgeind = 0;
    for (size_t i = 0; i < triangles.size*3; i++) {
        uint32_t twin = mesh.halfedges.data[i].twin;
        if (twin != (uint32_t)-1 && twin > i) continue; // a pair becomes one edge, at its later halfedge
        mesh.edges.data[edgeind].halfedge = i;
        mesh.halfedges.data[i].edge = edgeind;
        if (twin != (uint32_t)-1) mesh.halfedges.data[twin].edge = edgeind; // borders have none
        uint32_t v1 = mesh.halfedges.data[i].vertex;
        uint32_t v2 = mesh.halfedges.data[mesh.halfedges.data[i].next].vertex;
        vec3 dist;
        glm_vec3_sub(mesh.vertices.data[v1].position, mesh.vertices.data[v2].position, dist);
        mesh.sigma += glm_vec3_norm(dist);
        edgeind++;
    }
    HASHMAP_Edge_clear(&map);
    mesh.sigma = (mesh.sigma / ((float)(mesh.edges.size) + 1e-6)) * 2.0f;

    return mesh;
}

BOOL IsManifoldValid(const ManifoldMesh* manifold) {
    // validate half-edges
    for (size_t i = 0; i < manifold->halfedges.size; i++) {

        // validate border edges
        const uint32_t twin = manifold->halfedges.data[i].twin;
        if (twin == (uint32_t)-1) {
            logerror("Border twin detected on halfedge %lu - this mesh cannot be manifold", (long unsigned int)i);
            return FALSE;
        }

        // validate twins
        if (twin != (uint32_t)-1 && manifold->halfedges.data[twin].twin != i) {
            logerror("Corrupted twin detected - expected [%lu -> %lu -> %lu] but found [%lu -> %lu -> %lu]",
                (long unsigned int)i, (long unsigned int)twin, (long unsigned int)i,
                (long unsigned int)i, (long unsigned int)twin, (long unsigned int)manifold->halfedges.data[twin].twin);
            return FALSE;
        }

        // validate nexts existing
        if (manifold->halfedges.data[i].next >= manifold->halfedges.size) {
            logerror("Halfedge %lu is pointing to an invalid next %lu", (long unsigned int)i, (long unsigned int)manifold->halfedges.data[i].next);
            return FALSE;
        }

        // validate vertices existing
        if (manifold->halfedges.data[i].vertex >= manifold->vertices.size) {
            logerror("Halfedge %lu has a non-existent vertex %lu", (long unsigned int)i, (long unsigned int)manifold->halfedges.data[i].vertex);
            return FALSE;
        }

        // validate faces existing
        if (manifold->halfedges.data[i].face >= manifold->faces.size) {
            logerror("Halfedge %lu has a non-existent face %lu", (long unsigned int)i, (long unsigned int)manifold->halfedges.data[i].face);
            return FALSE;
        }

        // validate twins existing
        if (twin != (uint32_t)-1 && twin >= manifold->halfedges.size) {
            logerror("Out-of-bounds twin detected on halfedge %lu", (long unsigned int)i);
            return FALSE;
        }

        // validate nexts
        if (manifold->halfedges.data[i].next == i) {
            logerror("The next of halfedge %lu is pointing to itself", (long unsigned int)i);
            return FALSE;
        }

        // validate face closures
        int ncount = 0;
        uint32_t curr = i;
        while (manifold->halfedges.data[curr].next != i && ncount < 3) {
            curr = manifold->halfedges.data[curr].next;
            ncount++;
        }
        if (ncount != 2) {
            logerror("An unclosed halfedge face closure was detected on halfedge %lu", (long unsigned int)i);
            return FALSE;
        }

        // validate face pointers
        uint32_t fhe = manifold->faces.data[manifold->halfedges.data[i].face].halfedge;
        curr = fhe;
        while (TRUE) {
            if (curr == i) break;
            curr = manifold->halfedges.data[curr].next;
            if (curr == fhe) {
                logerror("Halfedge %lu points to a face that does not include it", (long unsigned int)i);
                return FALSE;
            }
        }

        // validate twin-face consistency
        if (twin != (uint32_t)-1 && manifold->halfedges.data[i].face == manifold->halfedges.data[twin].face) {
            logerror("Halfedge %lu points to the same face as its twin %lu", (long unsigned int)i, (long unsigned int)twin);
            return FALSE;
        }

        // validate twin-vertex consistency
        if (twin != (uint32_t)-1 && manifold->halfedges.data[i].vertex == manifold->halfedges.data[twin].vertex) {
            logerror("Halfedge %lu points to the same vertex as its twin %lu", (long unsigned int)i , (long unsigned int)twin);
            return FALSE;
        }

    }

    // validate vertices
    for (size_t i = 0; i < manifold->vertices.size; i++) {

        // validate vertex fan
        uint32_t start = manifold->vertices.data[i].halfedge;
        uint32_t curr = start;
        uint32_t visited = 0;
        while (TRUE) {
            uint32_t twin = manifold->halfedges.data[curr].twin;
            if (twin == (uint32_t)-1) break;
            curr = manifold->halfedges.data[twin].next;
            visited++;
            if (curr == start) {
                if (visited < 2) {
                    logerror("Vertex connectivity is less than 2 on vertex %lu", (long unsigned int)i);
                    return FALSE;
                }
                break;
            }
            if (visited >= manifold->edges.size) {
                logerror("Vertex connectivity is larger than possible on vertex %lu", (long unsigned int)i);
                return FALSE;
            }
        }

        // validate vertex mirroring
        if (manifold->halfedges.data[manifold->vertices.data[i].halfedge].vertex != i) {
            logerror("Vertex %lu's halfedge does not point back to the vertex", (long unsigned int)i);
            return FALSE;
        }
    }

    // validate edges
    for (size_t i = 0; i < manifold->edges.size; i++) {
        // validate edge mirroring
        if (manifold->halfedges.data[manifold->edges.data[i].halfedge].edge != i) {
            logerror("Edge %lu's halfedge does not point back to the edge", (long unsigned int)i);
            return FALSE;
        }
    }

    // Euler characteristic check
    size_t total = manifold->vertices.size - manifold->edges.size + manifold->faces.size;
    if (total != 2) {
        logerror("Euler characteristic check failed - mesh is not closed and manifold");
        return FALSE;
    }

    return TRUE;
}

void EdgeFlip(ManifoldMesh* manifold, uint32_t edge) {
    uint32_t h1 = manifold->edges.data[edge].halfedge;
    uint32_t h2 = manifold->halfedges.data[h1].next;
    uint32_t h3 = manifold->halfedges.data[h2].next;
    uint32_t h4 = manifold->halfedges.data[h1].twin;
    uint32_t h5 = manifold->halfedges.data[h4].next;
    uint32_t h6 = manifold->halfedges.data[h5].next;
    uint32_t v1 = manifold->halfedges.data[h4].vertex;
    uint32_t v2 = manifold->halfedges.data[h1].vertex;
    uint32_t f1 = manifold->halfedges.data[h1].face;
    uint32_t f2 = manifold->halfedges.data[h4].face;
    manifold->halfedges.data[h1].vertex = manifold->halfedges.data[h3].vertex;
    manifold->halfedges.data[h4].vertex = manifold->halfedges.data[h6].vertex;
    manifold->vertices.data[v1].halfedge = h2;
    manifold->vertices.data[v2].halfedge = h5;
    manifold->faces.data[f1].halfedge = h2;
    manifold->faces.data[f2].halfedge = h5;
    manifold->halfedges.data[h1].next = h6;
    manifold->halfedges.data[h2].next = h1;
    manifold->halfedges.data[h3].next = h5;
    manifold->halfedges.data[h4].next = h3;
    manifold->halfedges.data[h5].next = h4;
    manifold->halfedges.data[h6].next = h2;
    manifold->halfedges.data[h1].face = f1;
    manifold->halfedges.data[h2].face = f1;
    manifold->halfedges.data[h3].face = f2;
    manifold->halfedges.data[h4].face = f2;
    manifold->halfedges.data[h5].face = f2;
    manifold->halfedges.data[h6].face = f1;
}

void EdgeSplit(ManifoldMesh* manifold, uint32_t edge) {
    uint32_t h1 = manifold->edges.data[edge].halfedge;
    uint32_t h2 = manifold->halfedges.data[h1].next;
    uint32_t h3 = manifold->halfedges.data[h2].next;
    uint32_t h4 = manifold->halfedges.data[h1].twin;
    uint32_t h5 = manifold->halfedges.data[h4].next;
    uint32_t h6 = manifold->halfedges.data[h5].next;
    uint32_t h7 = manifold->halfedges.size;
    uint32_t h8 = manifold->halfedges.size + 1;
    uint32_t h9 = manifold->halfedges.size + 2;
    uint32_t h10 = manifold->halfedges.size + 3;
    uint32_t h11 = manifold->halfedges.size + 4;
    uint32_t h12 = manifold->halfedges.size + 5;
    uint32_t f1 = manifold->halfedges.data[h3].face;
    uint32_t f2 = manifold->halfedges.data[h5].face;
    uint32_t f3 = manifold->faces.size;
    uint32_t f4 = manifold->faces.size + 1;
    uint32_t v1 = manifold->halfedges.data[h6].vertex;
    uint32_t v2 = manifold->halfedges.data[h5].vertex;
    uint32_t v3 = manifold->halfedges.data[h3].vertex;
    uint32_t v4 = manifold->halfedges.data[h2].vertex;
    uint32_t v5 = manifold->vertices.size;
    uint32_t e1 = manifold->edges.size;
    uint32_t e2 = manifold->edges.size + 1;
    uint32_t e3 = manifold->edges.size + 2;
    ManifoldVertex v2s = manifold->vertices.data[v2];
    ManifoldVertex v4s = manifold->vertices.data[v4];
    ARRLIST_ManifoldVertex_add(&(manifold->vertices), (ManifoldVertex) { h4, {
        ((v2s.position[0] - v4s.position[0])/2.0f) + v4s.position[0],
        ((v2s.position[1] - v4s.position[1])/2.0f) + v4s.position[1],
        ((v2s.position[2] - v4s.position[2])/2.0f) + v4s.position[2]
    }, {0, 0, 0}}); // note that we are assuming we will not be using normals
    ARRLIST_ManifoldFace_add(&(manifold->faces), (ManifoldFace) { h6, manifold->faces.data[f2].material }); // h6 was in f2
    ARRLIST_ManifoldFace_add(&(manifold->faces), (ManifoldFace) { h2, manifold->faces.data[f1].material }); // h2 was in f1
    ARRLIST_ManifoldEdge_add(&(manifold->edges), (ManifoldEdge) { h7 });
    ARRLIST_ManifoldEdge_add(&(manifold->edges), (ManifoldEdge) { h9 });
    ARRLIST_ManifoldEdge_add(&(manifold->edges), (ManifoldEdge) { h11 });
    ARRLIST_ManifoldHalfEdge_add(&(manifold->halfedges), (ManifoldHalfEdge) { h8, h11, v4, e1, f3 });
    ARRLIST_ManifoldHalfEdge_add(&(manifold->halfedges), (ManifoldHalfEdge) { h7, h2, v5, e1, f4 });
    ARRLIST_ManifoldHalfEdge_add(&(manifold->halfedges), (ManifoldHalfEdge) { h10, h8, v3, e2, f4 });
    ARRLIST_ManifoldHalfEdge_add(&(manifold->halfedges), (ManifoldHalfEdge) { h9, h3, v5, e2, f2 });
    ARRLIST_ManifoldHalfEdge_add(&(manifold->halfedges), (ManifoldHalfEdge) { h12, h6, v5, e3, f3 });
    ARRLIST_ManifoldHalfEdge_add(&(manifold->halfedges), (ManifoldHalfEdge) { h11, h4, v1, e3, f1 });
    manifold->faces.data[f1].halfedge = h5;
    manifold->faces.data[f2].halfedge = h1;
    manifold->vertices.data[v1].halfedge = h6;
    manifold->vertices.data[v2].halfedge = h1;
    manifold->vertices.data[v3].halfedge = h3;
    manifold->vertices.data[v4].halfedge = h2;
    manifold->halfedges.data[h1].face = f2;
    manifold->halfedges.data[h2].face = f4;
    manifold->halfedges.data[h3].face = f2;
    manifold->halfedges.data[h4].face = f1;
    manifold->halfedges.data[h5].face = f1;
    manifold->halfedges.data[h6].face = f3;
    manifold->halfedges.data[h1].vertex = v2;
    manifold->halfedges.data[h2].vertex = v4;
    manifold->halfedges.data[h3].vertex = v3;
    manifold->halfedges.data[h4].vertex = v5;
    manifold->halfedges.data[h5].vertex = v2;
    manifold->halfedges.data[h6].vertex = v1;
    manifold->halfedges.data[h1].next = h10;
    manifold->halfedges.data[h2].next = h9;
    manifold->halfedges.data[h5].next = h12;
    manifold->halfedges.data[h6].next = h7;
}

void EdgeCollapse(ManifoldMesh* manifold, uint32_t edge) {
    uint32_t he = manifold->edges.data[edge].halfedge;
    uint32_t v1 = manifold->halfedges.data[he].vertex;
    uint32_t v2 = manifold->halfedges.data[manifold->halfedges.data[he].twin].vertex;
    vec3 midpoint;
    glm_vec3_add(manifold->vertices.data[v1].position, manifold->vertices.data[v2].position, midpoint);
    glm_vec3_scale(midpoint, 0.5f, midpoint);
    DirectedEdgeCollapse(manifold, edge, midpoint);
}

void DirectedEdgeCollapse(ManifoldMesh* manifold, uint32_t edge, vec3 position) {
    uint32_t h1 = manifold->edges.data[edge].halfedge;
    uint32_t h2 = manifold->halfedges.data[h1].next;
    uint32_t h3 = manifold->halfedges.data[h2].next;
    uint32_t h4 = manifold->halfedges.data[h1].twin;
    uint32_t h5 = manifold->halfedges.data[h4].next;
    uint32_t h6 = manifold->halfedges.data[h5].next;
    uint32_t h7 = manifold->halfedges.data[h6].twin;
    uint32_t h8 = manifold->halfedges.data[h5].twin;
    uint32_t h9 = manifold->halfedges.data[h3].twin;
    uint32_t h10 = manifold->halfedges.data[h2].twin;
    uint32_t e1 = edge;
    uint32_t e2 = manifold->halfedges.data[h3].edge;
    uint32_t e3 = manifold->halfedges.data[h2].edge;
    uint32_t e4 = manifold->halfedges.data[h5].edge;
    uint32_t e5 = manifold->halfedges.data[h6].edge;
    uint32_t f1 = manifold->halfedges.data[h1].face;
    uint32_t f2 = manifold->halfedges.data[h4].face;
    uint32_t v1 = manifold->halfedges.data[h1].vertex;
    uint32_t v2 = manifold->halfedges.data[h3].vertex;
    uint32_t v3 = manifold->halfedges.data[h4].vertex;
    uint32_t v4 = manifold->halfedges.data[h6].vertex;
    uint32_t walkstart = manifold->vertices.data[v1].halfedge;
    uint32_t curr = walkstart;
    do {
        if (manifold->halfedges.data[curr].vertex == v1)
            manifold->halfedges.data[curr].vertex = v3;
        uint32_t twin = manifold->halfedges.data[curr].twin;
        curr = manifold->halfedges.data[twin].next;
    } while (curr != walkstart);
    glm_vec3_copy(position, manifold->vertices.data[v3].position);
    manifold->halfedges.data[h9].twin = h10;
    manifold->halfedges.data[h10].twin = h9;
    manifold->halfedges.data[h8].twin = h7;
    manifold->halfedges.data[h7].twin = h8;
    manifold->vertices.data[v2].halfedge = h10;
    manifold->vertices.data[v3].halfedge = h7;
    manifold->vertices.data[v4].halfedge = h8;
    manifold->halfedges.data[h9].edge = e3;
    manifold->halfedges.data[h8].edge = e5;
    manifold->edges.data[e3].halfedge = h10;
    manifold->edges.data[e5].halfedge = h7;
    manifold->faces.data[f1].halfedge = (uint32_t)-1;
    manifold->faces.data[f2].halfedge = (uint32_t)-1;
    manifold->halfedges.data[h1].next = (uint32_t)-1;
    manifold->halfedges.data[h2].next = (uint32_t)-1;
    manifold->halfedges.data[h3].next = (uint32_t)-1;
    manifold->halfedges.data[h4].next = (uint32_t)-1;
    manifold->halfedges.data[h5].next = (uint32_t)-1;
    manifold->halfedges.data[h6].next = (uint32_t)-1;
    manifold->vertices.data[v1].halfedge = (uint32_t)-1;
    manifold->edges.data[e1].halfedge = (uint32_t)-1;
    manifold->edges.data[e2].halfedge = (uint32_t)-1;
    manifold->edges.data[e4].halfedge = (uint32_t)-1;
}

void SaveManifoldOBJ(const char* path, ManifoldMesh* manifold) {
    FILE* file = fopen(path, "w");
    if (file == NULL) {
        logerror("Unable to open file");
        return;
    }
    uint32_t* vertex_remapping = EZ_ALLOC(manifold->vertices.size, sizeof(uint32_t));
    size_t new_v_ind = 1;
    for (size_t i = 0; i < manifold->vertices.size; i++) {
        if (manifold->vertices.data[i].halfedge == (uint32_t)-1) {
            vertex_remapping[i] = (uint32_t)-1;
        } else {
            vertex_remapping[i] = new_v_ind++;
            ManifoldVertex v = manifold->vertices.data[i];
            fprintf(file, "v %.6f %.6f %.6f\n", v.position[0], v.position[1], v.position[2]);
        }
    }
    for (size_t i = 0; i < manifold->faces.size; i++) {
        uint32_t he = manifold->faces.data[i].halfedge;
        if (he != (uint32_t)-1) {
            uint32_t v1, v2, v3;
            v1 = vertex_remapping[manifold->halfedges.data[he].vertex];
            v2 = vertex_remapping[manifold->halfedges.data[manifold->halfedges.data[he].next].vertex];
            v3 = vertex_remapping[manifold->halfedges.data[manifold->halfedges.data[manifold->halfedges.data[he].next].next].vertex];
            fprintf(file, "f %u %u %u\n", (unsigned int)v1, (unsigned int)v2, (unsigned int)v3);
        }
    }
    EZ_FREE(vertex_remapping);
    fclose(file);
}

// the live vertices and faces of a manifold as a compact mesh (local vertex indices, face materials, no normals or uvs)
void ManifoldToMesh(const ManifoldMesh* manifold, ARRLIST_vec4* vertices, ARRLIST_Triangle* triangles) {
    ARRLIST_vec4_wipe(vertices);
    ARRLIST_Triangle_wipe(triangles);
    uint32_t* vertex_remapping = EZ_MINALLOC(manifold->vertices.size, sizeof(uint32_t));
    uint32_t new_v_ind = 0;
    for (size_t i = 0; i < manifold->vertices.size; i++) {
        if (manifold->vertices.data[i].halfedge == (uint32_t)-1) {
            vertex_remapping[i] = (uint32_t)-1;
        } else {
            vertex_remapping[i] = new_v_ind++;
            vec4 v = { manifold->vertices.data[i].position[0], manifold->vertices.data[i].position[1], manifold->vertices.data[i].position[2], 0.0f };
            ARRLIST_vec4_add(vertices, v);
        }
    }
    for (size_t i = 0; i < manifold->faces.size; i++) {
        uint32_t he = manifold->faces.data[i].halfedge;
        if (he != (uint32_t)-1) {
            uint32_t v1, v2, v3;
            v1 = vertex_remapping[manifold->halfedges.data[he].vertex];
            v2 = vertex_remapping[manifold->halfedges.data[manifold->halfedges.data[he].next].vertex];
            v3 = vertex_remapping[manifold->halfedges.data[manifold->halfedges.data[manifold->halfedges.data[he].next].next].vertex];
            ARRLIST_Triangle_add(triangles, (Triangle){ v1, v2, v3, (uint32_t)-1, (uint32_t)-1, (uint32_t)-1, manifold->faces.data[i].material, NO_UVS });
        }
    }
    EZ_FREE(vertex_remapping);
}

void SerialSubdivide(ManifoldMesh* manifold) {
    size_t original_edges_size = manifold->edges.size;
    size_t original_vertices_size = manifold->vertices.size;
    const float one_eighth = (1.0f/8.0f);
    const float three_eighths = (3.0f/8.0f);
    const float one_fourth = 0.25f;
    const float three_sixteenths = (3.0f/16.0f);
    const float five_eights = (5.0f/8.0f);

    // subdivide triangles
    for (size_t i = 0; i < original_edges_size; i++) {
        EdgeSplit(manifold, i);
    }
    for (size_t i = original_edges_size; i < manifold->edges.size; i++) {
        if ((i - original_edges_size)%3 == 0) continue;
        uint32_t he = manifold->edges.data[i].halfedge;
        uint32_t v1 = manifold->halfedges.data[he].vertex;
        uint32_t v2 = manifold->halfedges.data[manifold->halfedges.data[he].twin].vertex;
        if (v1 < original_vertices_size || v2 < original_vertices_size) {
            EdgeFlip(manifold, i);
        }
    }

    // set new vertex positions
    for (size_t i = original_vertices_size; i < manifold->vertices.size; i++) {
        uint32_t start = manifold->vertices.data[i].halfedge;
        uint32_t curr = start;
        BOOL extend = FALSE;
        BOOL override = FALSE;
        vec3 new_pos = { 0 };
        while (TRUE) {
            uint32_t twin = manifold->halfedges.data[curr].twin;
            curr = manifold->halfedges.data[twin].next;
            if (override) break;
            if (curr == start) {
                if (!extend) {
                    break;
                } else {
                    override = TRUE;
                }
            }
            uint32_t vertex = manifold->halfedges.data[twin].vertex;
            if (vertex < original_vertices_size) {
                extend = TRUE;
                glm_vec3_muladds(manifold->vertices.data[vertex].position, three_eighths, new_pos);
            } else if (extend) {
                extend = FALSE;
                uint32_t medium = twin;
                medium = manifold->halfedges.data[medium].next;
                medium = manifold->halfedges.data[medium].next;
                medium = manifold->halfedges.data[medium].twin;
                medium = manifold->halfedges.data[medium].next;
                medium = manifold->halfedges.data[medium].next;
                medium = manifold->halfedges.data[medium].vertex;
                EZ_ASSERT(medium < original_vertices_size, "Extended vertex was detected to not be an old vertex");
                glm_vec3_muladds(manifold->vertices.data[medium].position, one_eighth, new_pos);
            }
        }
        glm_vec3_copy(new_pos, manifold->vertices.data[i].position);
    }

    // set old vertex positions
    for (size_t i = 0; i < original_vertices_size; i++) {
        size_t degree = 0;
        uint32_t start = manifold->vertices.data[i].halfedge;
        uint32_t curr = start;
        vec3 new_pos = { 0 };
        do {
            degree++;
            uint32_t medium = manifold->halfedges.data[curr].next;
            medium = manifold->halfedges.data[medium].twin;
            medium = manifold->halfedges.data[medium].next;
            medium = manifold->halfedges.data[medium].twin;
            medium = manifold->halfedges.data[medium].next;
            medium = manifold->halfedges.data[medium].twin;
            medium = manifold->halfedges.data[medium].vertex;
            EZ_ASSERT(medium < original_vertices_size, "Extended vertex was detected to not be an old vertex");
            glm_vec3_add(manifold->vertices.data[medium].position, new_pos, new_pos);
            uint32_t twin = manifold->halfedges.data[curr].twin;
            curr = manifold->halfedges.data[twin].next;
        } while (curr != start);
        float u = three_sixteenths;
        if (degree != 3) {
            float overn = 1.0f / ((float)degree);
            u = (five_eights - powf(three_eighths + one_fourth * cos(2.0f*M_PI*overn), 2.0f)) * overn;
        }
        glm_vec3_scale(new_pos, u, new_pos);
        glm_vec3_muladds(manifold->vertices.data[i].position, 1.0f - (((float)degree)*u), new_pos);
        glm_vec3_copy(new_pos, manifold->vertices.data[i].position);
    }
}

void SerialSimplify(ManifoldMesh* manifold, size_t reduction) {
    ARRLIST_QuadricError qs = { 0 };
    ARRLIST_PQPAIR_CollapseTarget errors = { 0 };
    ARRLIST_QuadricError_zero(&qs, manifold->vertices.size);
    ARRLIST_PQPAIR_CollapseTarget_zero(&errors, manifold->edges.size);
    PQUEUE_CollapseTarget pq = { 0 };

    // initial quadrics
    for (size_t i = 0; i < manifold->faces.size; i++) {
        uint32_t he1 = manifold->faces.data[i].halfedge;
        uint32_t he2 = manifold->halfedges.data[he1].next;
        uint32_t he3 = manifold->halfedges.data[he2].next;
        uint32_t v1 = manifold->halfedges.data[he1].vertex;
        uint32_t v2 = manifold->halfedges.data[he2].vertex;
        uint32_t v3 = manifold->halfedges.data[he3].vertex;
        vec3 e1, e2, normal;
        glm_vec3_sub(manifold->vertices.data[v2].position, manifold->vertices.data[v1].position, e1);
        glm_vec3_sub(manifold->vertices.data[v3].position, manifold->vertices.data[v1].position, e2);
        glm_vec3_cross(e1, e2, normal);
        glm_vec3_normalize(normal);
        float a = normal[0];
        float b = normal[1];
        float c = normal[2];
        float d = -glm_vec3_dot(normal, manifold->vertices.data[v1].position);
        vec4 p = { a, b, c, d };
        mat4 Kp;
        glm_mat4_zero(Kp);
        for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) Kp[i][j] = p[i] * p[j];
        Mat4Add(qs.data[v1].Q, Kp, qs.data[v1].Q);
        Mat4Add(qs.data[v2].Q, Kp, qs.data[v2].Q);
        Mat4Add(qs.data[v3].Q, Kp, qs.data[v3].Q);
    }

    // build edge costs
    inline float calculate_edge_cost(uint32_t i, PQPAIR_CollapseTarget* output) {
        uint32_t halfedge = manifold->edges.data[i].halfedge;
        uint32_t v1 = manifold->halfedges.data[halfedge].vertex;
        uint32_t v2 = manifold->halfedges.data[manifold->halfedges.data[halfedge].twin].vertex;
        mat4 Q;
        Mat4Add(qs.data[v1].Q, qs.data[v2].Q, Q);
        vec3 optimal_position;
        mat3 A;
        vec3 b;
        vec3 _b;
        for (int i = 0; i < 3; i++) {
            for (int j = 0; j < 3; j++)
                A[i][j] = Q[i][j];
            b[i] = Q[i][3];
        }
        glm_vec3_negate_to(b, _b);
        if (fabs(glm_mat3_det(A)) < 1e-6f) {
            glm_vec3_add(manifold->vertices.data[v1].position, manifold->vertices.data[v2].position, optimal_position);
            glm_vec3_scale(optimal_position, 0.5f, optimal_position);
        } else {
            mat3 _A;
            glm_mat3_inv(A, _A);
            glm_mat3_mulv(_A, _b, optimal_position);
        }
        vec4 v = { optimal_position[0], optimal_position[1], optimal_position[2], 1.0f };
        vec4 tmp;
        glm_mat4_mulv(Q, v, tmp);
        output->value.edge = i;
        glm_vec3_copy(optimal_position, output->value.position);
        return glm_vec4_dot(v, tmp);
    }
    for (size_t i = 0; i < manifold->edges.size; i++) {
        float initial_cost = calculate_edge_cost(i, &(errors.data[i]));
        errors.data[i].cost = initial_cost;
    }
    PQUEUE_CollapseTarget_build(&pq, errors.data, errors.size);

    // collapse targets 
    for (size_t i = 0; i < reduction; i++) {
        if (pq.size == 0) {
            logerror("Ran out of valid edge collapses while simplifying");
            break;
        }
        CollapseTarget target = PQUEUE_CollapseTarget_pop(&pq);
        uint32_t edge = target.edge;
        if (!IsValidCollapse(manifold, edge)) {
            i--;
            continue;
        }
        uint32_t halfedge = manifold->edges.data[edge].halfedge;
        uint32_t v1 = manifold->halfedges.data[halfedge].vertex;
        uint32_t v2 = manifold->halfedges.data[manifold->halfedges.data[halfedge].twin].vertex;
        DirectedEdgeCollapse(manifold, edge, target.position);
        Mat4Add(qs.data[v1].Q, qs.data[v2].Q, qs.data[v2].Q);
        uint32_t curr = manifold->vertices.data[v2].halfedge;
        do {
            uint32_t edge = manifold->halfedges.data[curr].edge;
            float newcost = calculate_edge_cost(edge, &(pq.list[edge].pair));
            PQUEUE_CollapseTarget_update(&pq, edge, newcost);
            uint32_t twin = manifold->halfedges.data[curr].twin;
            curr = manifold->halfedges.data[twin].next;
        } while (curr != manifold->vertices.data[v2].halfedge);
    }

    PQUEUE_CollapseTarget_clear(&pq);
    ARRLIST_PQPAIR_CollapseTarget_clear(&errors);
    ARRLIST_QuadricError_clear(&qs);
}

void SerialFilter(ManifoldMesh* manifold, float smoothing) {
    ARRLIST_float deltas = { 0 };
    ARRLIST_float_zero(&deltas, manifold->vertices.size);
    for (size_t i = 0; i < manifold->vertices.size; i++) {
        float normalizer = 0.0f;
        float sum = 0.0f;
        uint32_t start = manifold->vertices.data[i].halfedge;
        uint32_t curr = start;
        do {
            uint32_t twin = manifold->halfedges.data[curr].twin;
            uint32_t vertex = manifold->halfedges.data[twin].vertex;
            vec3 d;
            glm_vec3_sub(manifold->vertices.data[vertex].position, manifold->vertices.data[i].position, d);
            float d2 = glm_vec3_norm2(d);
            float height = glm_vec3_dot(manifold->vertices.data[i].normal, d);
            float wc = exp(-d2 / (2.0f * manifold->sigma * manifold->sigma));
            float ws = exp(-(height*height) / (2.0f * smoothing * smoothing));
            float w = wc * ws;
            sum += w * height;
            normalizer += w;
            curr = manifold->halfedges.data[twin].next;
        } while (curr != start);
        deltas.data[i] = sum / normalizer;
    }
    for (size_t i = 0; i < manifold->vertices.size; i++) {
        vec3 n;
        glm_vec3_scale(manifold->vertices.data[i].normal, deltas.data[i], n);
        glm_vec3_add(manifold->vertices.data[i].position, n, manifold->vertices.data[i].position);
    }
    ARRLIST_float_clear(&deltas);
}

void SerialRemesh(ManifoldMesh* manifold, float nudge) {
    float average_distance = 0.0f;
    for (size_t i = 0; i < manifold->edges.size; i++) {
        uint32_t he = manifold->edges.data[i].halfedge;
        uint32_t twin = manifold->halfedges.data[he].twin;
        uint32_t v1 = manifold->halfedges.data[he].vertex;
        uint32_t v2 = manifold->halfedges.data[twin].vertex;
        vec3 e;
        glm_vec3_sub(manifold->vertices.data[v1].position, manifold->vertices.data[v2].position, e);
        average_distance += glm_vec3_norm(e);
    }
    average_distance /= (float)manifold->edges.size;
    float split_threshold = 4.0f * average_distance / 3.0f;
    float collapse_threshold = 4.0f * average_distance / 5.0f;
    size_t numedges = manifold->edges.size;
    for (size_t i = 0; i < numedges; i++) {
        uint32_t he = manifold->edges.data[i].halfedge;
        uint32_t twin = manifold->halfedges.data[he].twin;
        uint32_t v1 = manifold->halfedges.data[he].vertex;
        uint32_t v2 = manifold->halfedges.data[twin].vertex;
        vec3 e;
        glm_vec3_sub(manifold->vertices.data[v1].position, manifold->vertices.data[v2].position, e);
        float curr_distance = glm_vec3_norm(e);
        if (curr_distance > split_threshold) {
            EdgeSplit(manifold, i);
        }
    }
    numedges = manifold->edges.size;
    for (size_t i = 0; i < numedges; i++) {
        uint32_t he = manifold->edges.data[i].halfedge;
        if (he != (uint32_t)-1) {
            uint32_t twin = manifold->halfedges.data[he].twin;
            uint32_t v1 = manifold->halfedges.data[he].vertex;
            uint32_t v2 = manifold->halfedges.data[twin].vertex;
            vec3 e;
            glm_vec3_sub(manifold->vertices.data[v1].position, manifold->vertices.data[v2].position, e);
            float curr_distance = glm_vec3_norm(e);
            if (curr_distance < collapse_threshold) {
                if (IsValidCollapse(manifold, i)) EdgeCollapse(manifold, i);
            }
        }
    }
    for (size_t i = 0; i < manifold->edges.size; i++) {
        uint32_t he = manifold->edges.data[i].halfedge;
        if (he != (uint32_t)-1) {
            uint32_t twin = manifold->halfedges.data[he].twin;
            uint32_t v1 = manifold->halfedges.data[he].vertex;
            uint32_t v2 = manifold->halfedges.data[twin].vertex;
            uint32_t v3 = manifold->halfedges.data[manifold->halfedges.data[manifold->halfedges.data[he].next].next].vertex;
            uint32_t v4 = manifold->halfedges.data[manifold->halfedges.data[manifold->halfedges.data[twin].next].next].vertex;
            int d1 = (int)VertexDegree(manifold, v1);
            int d2 = (int)VertexDegree(manifold, v2);
            int d3 = (int)VertexDegree(manifold, v3);
            int d4 = (int)VertexDegree(manifold, v4);
            int before = (d1 - 6)*(d1 - 6) + (d2 - 6)*(d2 - 6) + (d3 - 6)*(d4 - 6) + (d4 - 6)*(d4 - 6);
            int after = (d1 - 7)*(d1 - 7) + (d2 - 7)*(d2 - 7) + (d3 - 5)*(d4 - 5) + (d4 - 5)*(d4 - 5);
            if (d1 != 3 && d2 != 3 && after < before) {
                EdgeFlip(manifold, i);
            }
        }
    }
    vec3* new_positions = EZ_ALLOC(manifold->vertices.size, sizeof(vec3));
    for (size_t i = 0; i < manifold->vertices.size; i++) {
        uint32_t start = manifold->vertices.data[i].halfedge;
        if (start != (uint32_t)-1) {
            uint32_t curr = start;
            size_t degree = 0;
            vec3 pos = { 0 };
            do {
                uint32_t twin = manifold->halfedges.data[curr].twin;
                degree++;
                glm_vec3_add(pos, manifold->vertices.data[manifold->halfedges.data[twin].vertex].position, pos);
                curr = manifold->halfedges.data[twin].next;
            } while (curr != start);
            glm_vec3_scale(pos, 1.0f / ((float)degree), pos);
            vec3 v, n;
            glm_vec3_sub(pos, manifold->vertices.data[i].position, v);
            float ndotv = glm_vec3_dot(manifold->vertices.data[i].normal, v);
            glm_vec3_scale(manifold->vertices.data[i].normal, ndotv, n);
            glm_vec3_sub(v, n, v);
            glm_vec3_scale(v, nudge, v);
            glm_vec3_add(v, manifold->vertices.data[i].position, new_positions[i]);
        }
    }
    for (size_t i = 0; i < manifold->vertices.size; i++) {
        if (manifold->vertices.data[i].halfedge != (uint32_t)-1) {
            glm_vec3_copy(new_positions[i], manifold->vertices.data[i].position);
        }
    }
    EZ_FREE(new_positions);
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

void CleanGeometryOperations() {
    if (!g_geometry.alive) return;
    for (uint32_t b = 0; b < GB_COUNT; b++) tgpu_buffer_destroy(&g_geometry.gpu, &g_geometry.buffers[b]);
    tgpu_kernel_destroy(&g_geometry.gpu, &g_geometry.kernel);
    tgpu_destroy(&g_geometry.gpu);
    memset(&g_geometry, 0, sizeof(g_geometry));
}
