#include "mesh.h"
#include "renderer/renderer.h"
#include "renderer/subsurface.h"
#include "ui/panels/edit.h"
#include <util/logger.h>

size_t NumMeshes() {
    Geometry* geo = RendererGeometry();
    return geo->meshes.size;
}

MeshDescriptor* MeshReference(size_t index) {
    Geometry* geo = RendererGeometry();
    return &(geo->meshes.data[index]);
}

char** MeshNameReference(size_t index) {
    Geometry* geo = RendererGeometry();
    return &(geo->meshnames.data[index]);
}

void SubmitMeshDescriptor(MeshDescriptor md, const char* name) {
    Geometry* geo = RendererGeometry();
    ARRLIST_MeshDescriptor_add(&(geo->meshes), md);
    char* b = EZ_ALLOC(MAX_MESH_NAME_SIZE + 1, sizeof(char));
    strncpy(b, name, MAX_MESH_NAME_SIZE);
    ARRLIST_DynamicString_add(&(geo->meshnames), b);
    UpdateMeshes();
}

void ClearMeshDescriptors() {
    Geometry* geo = RendererGeometry();
    for (size_t i = 0; i < geo->meshnames.size; i++)
        EZ_FREE(geo->meshnames.data[i]);
    ARRLIST_DynamicString_clear(&geo->meshnames);
    ARRLIST_MeshDescriptor_clear(&geo->meshes);
}

void UpdateObjectTransform(size_t i) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(i < geo->meshes.size, "Cannot set object transform due to index out of bounds");
    mat4 T, R, S, TR, transform;
    glm_mat4_identity(T);
    glm_mat4_identity(R);
    glm_mat4_identity(S);
    glm_translate(T, geo->meshes.data[i].translate);
    glm_rotate_x(R, glm_rad(geo->meshes.data[i].rotate[0]), R);
    glm_rotate_y(R, glm_rad(geo->meshes.data[i].rotate[1]), R);
    glm_rotate_z(R, glm_rad(geo->meshes.data[i].rotate[2]), R);
    glm_scale(S, geo->meshes.data[i].scale);
    glm_mat4_mul(T, R, TR);
    glm_mat4_mul(TR, S, transform);
    memcpy(geo->meshes.data[i].transform, transform, sizeof(mat4));
    UpdateMeshes();
}

void UpdateMeshes() {
    Geometry* geo = RendererGeometry();
    geo->changes.update_meshes = TRUE;
}

size_t FindMeshFromTriangle(TriangleID tid) {
    Geometry* geo = RendererGeometry();
    size_t lo = 0, hi = geo->meshes.size;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (geo->meshes.data[mid].tstart <= tid) lo = mid + 1;
        else hi = mid;
    }
    if (lo == 0) return (size_t)-1;
    MeshDescriptor* md = &(geo->meshes.data[lo - 1]);
    if (md->tend < md->tstart || md->tend == (TriangleID)-1 || tid > md->tend) return (size_t)-1;
    return lo - 1;
}

BOOL FindTriangleTransform(TriangleID tid, mat4 dest) {
    glm_mat4_identity(dest);
    size_t mid = FindMeshFromTriangle(tid);
    if (mid != (size_t)-1) {
        MeshDescriptor* md = MeshReference(mid);
        if (md->disabled) {
            glm_mat4_zero(dest);
        } else {
            memcpy(dest, md->transform, sizeof(mat4));
        }
        return TRUE;
    }
    return FALSE;
}

BOOL FindVertexTransform(VertexID vid, mat4 dest) {
    Geometry* geo = RendererGeometry();
    glm_mat4_identity(dest);
    size_t lo = 0, hi = geo->meshes.size;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (geo->meshes.data[mid].start <= vid) lo = mid + 1;
        else hi = mid;
    }
    if (lo == 0) return FALSE;
    MeshDescriptor* md = &(geo->meshes.data[lo - 1]);
    if (md->end < md->start || md->end == (VertexID)-1 || vid > md->end) return FALSE;
    if (md->disabled) {
        glm_mat4_zero(dest);
        return TRUE;
    }
    memcpy(dest, md->transform, sizeof(mat4));
    return TRUE;
}

static size_t ExclusiveAttributeRange(size_t tstart, size_t tcount, BOOL uvs, uint32_t* first) {
    Geometry* geo = RendererGeometry();
    size_t available = uvs ? geo->uvs.size : geo->normals.size;
    uint32_t amin = UINT32_MAX;
    uint32_t amax = 0;
    for (size_t t = tstart; t < tstart + tcount; t++) {
        Triangle* tri = &(geo->triangles.data[t]);
        uint32_t as[] = { uvs ? tri->at : tri->an, uvs ? tri->bt : tri->bn, uvs ? tri->ct : tri->cn };
        for (size_t k = 0; k < 3; k++) {
            if (as[k] == (uint32_t)-1) continue;
            if (as[k] < amin) amin = as[k];
            if (as[k] > amax) amax = as[k];
        }
    }
    if (!(amin <= amax && amax < available)) return 0;
    for (size_t t = 0; t < geo->triangles.size; t++) {
        if (t >= tstart && t < tstart + tcount) continue;
        Triangle* tri = &(geo->triangles.data[t]);
        uint32_t as[] = { uvs ? tri->at : tri->an, uvs ? tri->bt : tri->bn, uvs ? tri->ct : tri->cn };
        for (size_t k = 0; k < 3; k++)
            if (as[k] != (uint32_t)-1 && as[k] >= amin && as[k] <= amax) return 0;
    }
    *first = amin;
    return (size_t)amax - amin + 1;
}

static void RemoveAttributeRange(BOOL uvs, uint32_t first, size_t count) {
    Geometry* geo = RendererGeometry();
    if (count == 0) return;
    if (uvs) ARRLIST_REMOVE_RANGE(geo->uvs, first, count)
    else ARRLIST_REMOVE_RANGE(geo->normals, first, count)
    for (size_t t = 0; t < geo->triangles.size; t++) {
        Triangle* tri = &(geo->triangles.data[t]);
        uint32_t* as[] = { uvs ? &(tri->at) : &(tri->an), uvs ? &(tri->bt) : &(tri->bn), uvs ? &(tri->ct) : &(tri->cn) };
        for (size_t k = 0; k < 3; k++)
            if (*(as[k]) != (uint32_t)-1 && *(as[k]) >= first + count) *(as[k]) -= (uint32_t)count;
    }
}

#define ARRLIST_SPLICE_RANGE(list, first, removed, src, count) { \
    size_t _sr_first = (first), _sr_removed = (removed), _sr_count = (count); \
    size_t _sr_size = (list).size - _sr_removed + _sr_count; \
    if (_sr_size > (list).maxsize) { \
        size_t _sr_max = (list).maxsize ? (list).maxsize : 1; \
        while (_sr_max < _sr_size) _sr_max *= 2; \
        (list).data = (list).maxsize ? EZ_REALLOC((list).data, _sr_max, sizeof(*((list).data))) : EZ_ALLOC(_sr_max, sizeof(*((list).data))); \
        (list).maxsize = _sr_max; \
    } \
    memmove(&((list).data[_sr_first + _sr_count]), &((list).data[_sr_first + _sr_removed]), \
        ((list).size - _sr_first - _sr_removed) * sizeof(*((list).data))); \
    if (_sr_count > 0) memcpy(&((list).data[_sr_first]), (src), _sr_count * sizeof(*((list).data))); \
    (list).size = _sr_size; \
}

static BOOL MeshRanges(size_t id, size_t* vcount, size_t* tcount) {
    Geometry* geo = RendererGeometry();
    MeshDescriptor* md = &(geo->meshes.data[id]);
    BOOL has_tris = !(md->tend < md->tstart || md->tend == (TriangleID)-1);
    BOOL has_verts = !(md->end < md->start || md->end == (VertexID)-1);
    *tcount = has_tris ? (size_t)md->tend - md->tstart + 1 : 0;
    *vcount = has_verts ? (size_t)md->end - md->start + 1 : 0;
    return has_tris && has_verts &&
        md->tstart + *tcount <= geo->triangles.size && md->start + *vcount <= geo->vertices.size;
}

void UpdateMeshBounds(size_t id) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(id < geo->meshes.size, "Cannot update the bounds of a non-existant mesh");
    MeshDescriptor* md = &(geo->meshes.data[id]);
    size_t vcount, tcount;
    if (!MeshRanges(id, &vcount, &tcount)) return;
    vec3 min = { FLT_MAX, FLT_MAX, FLT_MAX };
    vec3 max = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (size_t v = md->start; v < md->start + vcount; v++) {
        glm_vec3_minv(geo->vertices.data[v], min, min);
        glm_vec3_maxv(geo->vertices.data[v], max, max);
    }
    for (int i = 0; i < 3; i++) {
        md->center[i] = (min[i] + max[i]) * 0.5f;
        md->extents[i] = (max[i] - min[i]) * 0.5f;
    }
    UpdateMeshes();
}

BOOL MeshIsolated(size_t id) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(id < geo->meshes.size, "Cannot inspect a non-existant mesh");
    MeshDescriptor* md = &(geo->meshes.data[id]);
    size_t vcount, tcount;
    if (!MeshRanges(id, &vcount, &tcount)) return FALSE;
    for (size_t t = 0; t < geo->triangles.size; t++) {
        BOOL own = t >= md->tstart && t < md->tstart + tcount;
        Triangle* tri = &(geo->triangles.data[t]);
        VertexID vs[] = { tri->a, tri->b, tri->c };
        for (size_t k = 0; k < 3; k++)
            if (own != (vs[k] >= md->start && vs[k] < md->start + vcount)) return FALSE;
    }
    return TRUE;
}

BOOL ReplaceMeshGeometry(size_t id, const vec4* vertices, size_t nv, const Triangle* triangles, size_t nt) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(id < geo->meshes.size, "Cannot replace the geometry of a non-existant mesh");
    MeshDescriptor md = geo->meshes.data[id];
    size_t vcount, tcount;
    if (nv == 0 || nt == 0 || !MeshIsolated(id) || !MeshRanges(id, &vcount, &tcount)) {
        logerror("Mesh %zu does not own a separate set of triangles and vertices that can be replaced", id);
        return FALSE;
    }
    if (md.pose != (uint32_t)-1) {
        logerror("Mesh %zu is rigged - changing its vertices would invalidate the skin", id);
        return FALSE;
    }
    for (size_t t = 0; t < nt; t++) {
        if (triangles[t].a >= nv || triangles[t].b >= nv || triangles[t].c >= nv || triangles[t].material >= geo->materials.size) {
            logerror("Replacement triangle %zu of mesh %zu is invalid", t, id);
            return FALSE;
        }
    }

    // attributes only the old triangles used go away with them
    uint32_t nfirst = 0, ufirst = 0;
    size_t ncount = ExclusiveAttributeRange(md.tstart, tcount, FALSE, &nfirst);
    size_t ucount = ExclusiveAttributeRange(md.tstart, tcount, TRUE, &ufirst);
    RemoveAttributeRange(FALSE, nfirst, ncount);
    RemoveAttributeRange(TRUE, ufirst, ucount);

    // splice in the new triangles and vertices, then move everything that comes after them
    Triangle* placed = EZ_ALLOC(nt, sizeof(Triangle));
    for (size_t t = 0; t < nt; t++) {
        placed[t] = triangles[t];
        placed[t].a += md.start;
        placed[t].b += md.start;
        placed[t].c += md.start;
        placed[t].an = placed[t].bn = placed[t].cn = (uint32_t)-1;
        placed[t].at = placed[t].bt = placed[t].ct = NO_UV;
    }
    ARRLIST_SPLICE_RANGE(geo->triangles, md.tstart, tcount, placed, nt);
    EZ_FREE(placed);
    ARRLIST_SPLICE_RANGE(geo->vertices, md.start, vcount, vertices, nv);
    int64_t dv = (int64_t)nv - (int64_t)vcount;
    int64_t dt = (int64_t)nt - (int64_t)tcount;
    for (size_t t = 0; t < geo->triangles.size; t++) {
        if (t >= md.tstart && t < md.tstart + nt) continue;
        Triangle* tri = &(geo->triangles.data[t]);
        if (tri->a >= md.start + vcount) tri->a = (VertexID)(tri->a + dv);
        if (tri->b >= md.start + vcount) tri->b = (VertexID)(tri->b + dv);
        if (tri->c >= md.start + vcount) tri->c = (VertexID)(tri->c + dv);
    }
    for (size_t i = 0; i < geo->meshes.size; i++) {
        MeshDescriptor* other = &(geo->meshes.data[i]);
        if (i == id) {
            other->end = (VertexID)(md.start + nv - 1);
            other->tend = (TriangleID)(md.tstart + nt - 1);
            continue;
        }
        if (other->tstart >= md.tstart + tcount) {
            other->tstart = (TriangleID)(other->tstart + dt);
            if (other->tend != (TriangleID)-1) other->tend = (TriangleID)(other->tend + dt);
        }
        if (other->start >= md.start + vcount) {
            other->start = (VertexID)(other->start + dv);
            if (other->end != (VertexID)-1) other->end = (VertexID)(other->end + dv);
        }
    }
    ReplaceLockRange(md.start, vcount, nv);
    RebuildConnectivity();
    if (geo->emissives.size > 0) RefreshEmissives();
    EditType type;
    size_t index;
    if (GetEditTarget(&type, &index) && (type == EDIT_SINGLE_TRIANGLE || type == EDIT_SINGLE_VERTEX))
        DeselectEditTarget();
    SubsurfaceMeshChanged(id);
    UpdateMeshBounds(id);
    UpdateNormals();
    UpdateUVs();
    UpdateVertices();
    UpdateTriangles();
    UpdateMeshes();
    UpdateEmissives();
    return TRUE;
}

BOOL ReplaceMeshNormals(size_t id, const vec3* normals, size_t nn, const uint32_t* corners) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(id < geo->meshes.size, "Cannot replace the normals of a non-existant mesh");
    MeshDescriptor* md = &(geo->meshes.data[id]);
    size_t vcount, tcount;
    if (!MeshRanges(id, &vcount, &tcount)) {
        logerror("Mesh %zu has no triangles to set normals on", id);
        return FALSE;
    }
    if (corners != NULL) {
        for (size_t c = 0; c < tcount * 3; c++) {
            if (corners[c] >= nn) {
                logerror("Normal corner %zu of mesh %zu is out of range", c, id);
                return FALSE;
            }
        }
    }
    uint32_t first = 0;
    size_t count = ExclusiveAttributeRange(md->tstart, tcount, FALSE, &first);
    RemoveAttributeRange(FALSE, first, count);
    uint32_t base = (uint32_t)geo->normals.size;
    for (size_t i = 0; corners != NULL && i < nn; i++) {
        vec4 n = { normals[i][0], normals[i][1], normals[i][2], 0.0f };
        ARRLIST_vec4_add(&(geo->normals), n);
    }
    for (size_t t = 0; t < tcount; t++) {
        Triangle* tri = &(geo->triangles.data[md->tstart + t]);
        tri->an = corners != NULL ? base + corners[3 * t + 0] : (uint32_t)-1;
        tri->bn = corners != NULL ? base + corners[3 * t + 1] : (uint32_t)-1;
        tri->cn = corners != NULL ? base + corners[3 * t + 2] : (uint32_t)-1;
    }
    UpdateNormals();
    UpdateTriangles();
    return TRUE;
}

BOOL DeleteMesh(size_t id) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(id < geo->meshes.size, "Cannot delete a non-existant mesh");
    MeshDescriptor md = { 0 };
    memcpy(&md, &(geo->meshes.data[id]), sizeof(MeshDescriptor));
    BOOL has_tris = !(md.tend < md.tstart || md.tend == (TriangleID)-1);
    BOOL has_verts = !(md.end < md.start || md.end == (VertexID)-1);
    BOOL has_splats = !(md.send < md.sstart || md.send == (uint32_t)-1);
    size_t tcount = has_tris ? (size_t)md.tend - md.tstart + 1 : 0;
    size_t vcount = has_verts ? (size_t)md.end - md.start + 1 : 0;
    size_t gcount = has_splats ? (size_t)md.send - md.sstart + 1 : 0;
    if (md.tstart + tcount > geo->triangles.size || md.start + vcount > geo->vertices.size ||
        md.sstart + gcount > geo->splats.size) {
        logerror("Mesh %zu describes triangles/vertices/splats outside of the scene", id);
        return FALSE;
    }
    for (size_t t = 0; t < geo->triangles.size; t++) {
        if (t >= md.tstart && t < md.tstart + tcount) continue;
        Triangle tri = geo->triangles.data[t];
        VertexID vs[] = { tri.a, tri.b, tri.c };
        for (size_t k = 0; k < 3; k++) {
            if (vs[k] >= md.start && vs[k] < md.start + vcount) {
                logerror("Cannot delete mesh %zu: triangle %zu outside of it uses its vertices", id, t);
                return FALSE;
            }
        }
    }
    uint32_t nfirst = 0, ufirst = 0;
    size_t ncount = ExclusiveAttributeRange(md.tstart, tcount, FALSE, &nfirst);
    size_t ucount = ExclusiveAttributeRange(md.tstart, tcount, TRUE, &ufirst);
    RemoveAttributeRange(FALSE, nfirst, ncount);
    RemoveAttributeRange(TRUE, ufirst, ucount);
    ARRLIST_REMOVE_RANGE(geo->triangles, md.tstart, tcount);
    for (size_t t = 0; vcount && t < geo->triangles.size; t++) {
        Triangle* tri = &(geo->triangles.data[t]);
        if (tri->a >= md.start + vcount) tri->a -= (uint32_t)vcount;
        if (tri->b >= md.start + vcount) tri->b -= (uint32_t)vcount;
        if (tri->c >= md.start + vcount) tri->c -= (uint32_t)vcount;
    }
    ARRLIST_REMOVE_RANGE(geo->vertices, md.start, vcount);
    if (gcount) ARRLIST_REMOVE_RANGE(geo->splats, md.sstart, gcount);
    size_t scount = 0;
    if (md.pose != (uint32_t)-1 && (size_t)md.skinstart + vcount <= geo->skins.size) {
        scount = vcount;
        ARRLIST_REMOVE_RANGE(geo->skins, md.skinstart, scount);
    }
    if (md.pose != (uint32_t)-1) {
        size_t aidx = md.pose / MAX_BONES;
        if (aidx < geo->animations.size) {
            FreeMeshAnimation(&(geo->animations.data[aidx]));
            ARRLIST_MeshAnimation_remove(&(geo->animations), aidx);
        }
        ARRLIST_REMOVE_RANGE(geo->poses, md.pose, (size_t)MAX_BONES);
    }
    for (size_t i = 0; i < geo->animations.size; i++) {
        size_t meshid;
        memcpy(&meshid, &(geo->animations.data[i].meshid), sizeof(size_t));
        if (meshid > id) {
            meshid--;
            memcpy(&(geo->animations.data[i].meshid), &meshid, sizeof(size_t));
        }
    }
    EZ_FREE(geo->meshnames.data[id]);
    ARRLIST_DynamicString_remove(&(geo->meshnames), id);
    ARRLIST_MeshDescriptor_remove(&(geo->meshes), id);
    for (size_t i = 0; i < geo->meshes.size; i++) {
        MeshDescriptor* other = &(geo->meshes.data[i]);
        if (tcount && other->tstart >= md.tstart + tcount) {
            other->tstart -= (uint32_t)tcount;
            if (other->tend != (TriangleID)-1) other->tend -= (uint32_t)tcount;
        }
        if (vcount && other->start >= md.start + vcount) {
            other->start -= (uint32_t)vcount;
            if (other->end != (VertexID)-1) other->end -= (uint32_t)vcount;
        }
        if (gcount && other->sstart >= md.sstart + gcount) {
            other->sstart -= (uint32_t)gcount;
            if (other->send != (uint32_t)-1) other->send -= (uint32_t)gcount;
        }
        if (scount && other->skinstart >= md.skinstart + scount) other->skinstart -= (uint32_t)scount;
        if (md.pose != (uint32_t)-1 && other->pose != (uint32_t)-1 && other->pose > md.pose) other->pose -= MAX_BONES;
    }
    RemoveLockRange(md.start, vcount);
    RebuildConnectivity();
    if (geo->emissives.size > 0) RefreshEmissives();
    EditType type;
    size_t index;
    if (GetEditTarget(&type, &index) && (type == EDIT_SINGLE_TRIANGLE || type == EDIT_SINGLE_VERTEX))
        DeselectEditTarget();
    FixDeleteEditTarget(EDIT_MESH, id);
    SubsurfaceMeshDeleted(id);
    UpdateNormals();
    UpdateUVs();
    UpdateVertices();
    UpdateTriangles();
    UpdateMeshes();
    UpdateSkins();
    UpdatePoses();
    UpdateEmissives();
    if (gcount) UpdateSplats();
    return TRUE;
}
