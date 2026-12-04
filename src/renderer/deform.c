#include "deform.h"
#include "renderer/renderer.h"
#include "renderer/rmath.h"
#include <util/logger.h>

#ifndef NO_MESH_MANIPULATION_SUPPORT
static cholmod_common g_cholmod = { 0 };
#endif

void InitializeDeformation() {
    #ifndef NO_MESH_MANIPULATION_SUPPORT
    cholmod_start(&g_cholmod);
    #endif
}

static void CleanARAP() {
    #ifndef NO_MESH_MANIPULATION_SUPPORT
    Geometry* geo = RendererGeometry();
    {
        EZ_FREE(geo->arap.values);
        EZ_FREE(geo->arap.cindices);
        EZ_FREE(geo->arap.rpointers);
        EZ_FREE(geo->arap.rcounts);
        EZ_FREE(geo->arap.cursor);
        EZ_FREE(geo->arap.diag);
        EZ_FREE(geo->arap.originals);
        EZ_FREE(geo->arap.rotations);
        EZ_FREE(geo->arap.covariance);
        EZ_FREE(geo->arap.v2f);
        EZ_FREE(geo->arap.f2v);
        EZ_FREE(geo->arap.b);
        EZ_FREE(geo->arap.Ai_back);
        EZ_FREE(geo->arap.z);
        EZ_FREE(geo->arap.u);
        EZ_FREE(geo->arap.normals);
        EZ_FREE(geo->arap.areas);
        if (geo->arap.A != NULL) cholmod_free_sparse(&geo->arap.A, &g_cholmod);
        if (geo->arap.L != NULL) cholmod_free_factor(&geo->arap.L, &g_cholmod);
    }
    geo->arap.values = NULL;
    geo->arap.cindices = NULL;
    geo->arap.rpointers = NULL;
    geo->arap.rcounts = NULL;
    geo->arap.cursor = NULL;
    geo->arap.diag = NULL;
    geo->arap.originals = NULL;
    geo->arap.rotations = NULL;
    geo->arap.covariance = NULL;
    geo->arap.v2f = NULL;
    geo->arap.f2v = NULL;
    geo->arap.b = NULL;
    geo->arap.A = NULL;
    geo->arap.L = NULL;
    geo->arap.Ai_back = NULL;
    geo->arap.z = NULL;
    geo->arap.u = NULL;
    geo->arap.normals = NULL;
    geo->arap.areas = NULL;
    geo->arap.rows = 0;
    geo->arap.nnz = 0;
    geo->arap.max_nnz = 0;
    geo->arap.max_rows = 0;
    #endif
}

#ifndef NO_MESH_MANIPULATION_SUPPORT
static float EdgeWeight(Edge e) {
    Geometry* geo = RendererGeometry();
    EdgeMeta em = HASHMAP_EdgeGlue_get(&(geo->glue), e);
    TriangleID tris[2] = { em.a, em.b };
    size_t cp = 0;
    VertexID c[2] = { 0 };
    VertexID a = e.a;
    VertexID b = e.b;
    for (size_t i = 0; i < 2; i++) {
        if (tris[i] == (TriangleID)-1) continue;
        Triangle t = geo->triangles.data[tris[i]];
        VertexID abc[3] = { t.a, t.b, t.c };
        for (size_t j = 0; j < 3; j++) {
            if (abc[j] != a && abc[j] != b) {
                c[cp] = abc[j];
                cp++;
            }
        }
    }
    EZ_ASSERT(cp == 1 || cp == 2, "Broken connectivity detected");
    float weight = 0.0f;
    for (size_t i = 0; i < cp; i++) {
        vec3 u, v, cross;
        glm_vec3_sub(geo->vertices.data[a], geo->vertices.data[c[i]], u);
        glm_vec3_sub(geo->vertices.data[b], geo->vertices.data[c[i]], v);
        glm_vec3_cross(u, v, cross);
        weight += glm_vec3_dot(u, v) / glm_vec3_norm(cross);
    }
    em.weight = fmaxf(weight / ((float)cp), 1e-6f);
    glm_vec3_sub(geo->vertices.data[a], geo->vertices.data[b], em.pij);
    HASHMAP_EdgeGlue_set(&(geo->glue), e, em);
    return em.weight;
}
#endif

static void ReconstructARAP() {
    #ifndef NO_MESH_MANIPULATION_SUPPORT
    Geometry* geo = RendererGeometry();
    inline BOOL isunlocked(size_t i) { return geo->arap.v2f[i] != (size_t)-1; }
    inline void saferealloc(void** ptr, size_t x, size_t y) {
        if (*ptr == NULL) *ptr = EZ_ALLOC(x, y);
        else *ptr = EZ_REALLOC(*ptr, x, y);
    }
    if (geo->arap.A != NULL) {
        cholmod_free_sparse(&geo->arap.A, &g_cholmod);
        cholmod_free_factor(&geo->arap.L, &g_cholmod);
    }
    size_t nnz = 2 * geo->glue.size + geo->vertices.size;
    size_t nrows = geo->vertices.size + 1;
    if (nnz > geo->arap.max_nnz) {
        saferealloc((void**)&geo->arap.cindices, nnz, sizeof(size_t));
        saferealloc((void**)&geo->arap.values, nnz, sizeof(double));
        geo->arap.max_nnz = nnz;
    }
    if (nrows > geo->arap.max_rows) {
        saferealloc((void**)&geo->arap.rpointers, nrows, sizeof(size_t));
        saferealloc((void**)&geo->arap.rcounts, nrows - 1, sizeof(size_t));
        saferealloc((void**)&geo->arap.cursor, nrows - 1, sizeof(size_t));
        saferealloc((void**)&geo->arap.diag, nrows - 1, sizeof(double));
        saferealloc((void**)&geo->arap.originals, nrows - 1, sizeof(vec4));
        saferealloc((void**)&geo->arap.v2f, nrows - 1, sizeof(size_t));
        saferealloc((void**)&geo->arap.f2v, nrows - 1, sizeof(size_t));
        saferealloc((void**)&geo->arap.Ai_back, nrows - 1, sizeof(int));
        saferealloc((void**)&geo->arap.rotations, nrows - 1, sizeof(mat3));
        saferealloc((void**)&geo->arap.b, nrows - 1, sizeof(vec3));
        saferealloc((void**)&geo->arap.covariance, nrows - 1, sizeof(mat3));
        saferealloc((void**)&geo->arap.z, nrows - 1, sizeof(vec3));
        saferealloc((void**)&geo->arap.u, nrows - 1, sizeof(vec3));
        saferealloc((void**)&geo->arap.normals, nrows - 1, sizeof(vec3));
        saferealloc((void**)&geo->arap.areas, nrows - 1, sizeof(float));
        geo->arap.max_rows = nrows;
    }
    memcpy(geo->arap.originals, geo->vertices.data, geo->vertices.size * sizeof(vec4));
    geo->arap.rows = 0;
    memset(geo->arap.rcounts, 0, (nrows - 1)*sizeof(size_t));
    for (size_t i = 0; i < geo->vertices.size; i++) {
        glm_mat3_identity(geo->arap.rotations[i]);
        glm_vec3_zero(geo->arap.normals[i]);
        geo->arap.areas[i] = 0.0f;
        if (HASHMAP_Locks_has(&(geo->locks), i) && HASHMAP_Locks_get(&(geo->locks), i)) {
            geo->arap.v2f[i] = (size_t)-1;
        } else {
            geo->arap.v2f[i] = geo->arap.rows;
            geo->arap.f2v[geo->arap.rows] = i;
            geo->arap.rcounts[geo->arap.rows] = 1;
            geo->arap.rows++;
        }
    }
    size_t double_free_edges = 0;
    for (size_t i = 0; i < geo->edges.size; i++) {
        Edge e = geo->edges.data[i];
        if (isunlocked(e.a) && isunlocked(e.b)) {
            geo->arap.rcounts[geo->arap.v2f[e.a]]++;
            geo->arap.rcounts[geo->arap.v2f[e.b]]++;
            double_free_edges++;
        }
    }
    geo->arap.rpointers[0] = 0;
    for (size_t i = 0; i < geo->arap.rows; i++) {
        geo->arap.rpointers[i + 1] =
            geo->arap.rpointers[i] + geo->arap.rcounts[i];
        geo->arap.cursor[i] = geo->arap.rpointers[i];
        geo->arap.diag[i] = 1e-6;
    }
    for (size_t i = 0; i < geo->edges.size; i++) {
        Edge e = geo->edges.data[i];
        double w = EdgeWeight(e);
        size_t fa = geo->arap.v2f[e.a];
        size_t fb = geo->arap.v2f[e.b];
        if (isunlocked(e.a) && isunlocked(e.b)) {
            size_t i_index = geo->arap.cursor[fa]++;
            size_t j_index = geo->arap.cursor[fb]++;
            geo->arap.cindices[i_index] = fb;
            geo->arap.values[i_index] = -w;
            geo->arap.cindices[j_index] = fa;
            geo->arap.values[j_index] = -w;
        }
        if (isunlocked(e.a)) geo->arap.diag[fa] += w;
        if (isunlocked(e.b)) geo->arap.diag[fb] += w;
    }
    for (size_t i = 0; i < geo->arap.rows; i++) {
        size_t idx = geo->arap.cursor[i]++;
        geo->arap.cindices[idx] = i;
        geo->arap.values[idx] = geo->arap.diag[i];
    }
    geo->arap.nnz = geo->arap.rows + 2 * double_free_edges;
    geo->arap.A = cholmod_allocate_sparse(
        geo->arap.rows,
        geo->arap.rows,
        geo->arap.nnz,
        1, 1, -1, CHOLMOD_REAL, &g_cholmod);
    int* Ap = (int*)geo->arap.A->p;
    int* Ai = (int*)geo->arap.A->i;
    double* Ax = (double*)geo->arap.A->x;
    for (size_t i = 0; i <= geo->arap.rows; i++) Ap[i] = 0;
    for (size_t i = 0; i < geo->arap.nnz; i++) Ap[geo->arap.cindices[i] + 1]++;
    for (size_t i = 0; i < geo->arap.rows; i++) {
        Ap[i + 1] += Ap[i];
        geo->arap.Ai_back[i] = Ap[i];
    }
    for (size_t i = 0; i < geo->arap.rows; i++) {
        for (size_t j = geo->arap.rpointers[i]; j < geo->arap.rpointers[i + 1]; j++) {
            size_t col = geo->arap.cindices[j];
            size_t dst = geo->arap.Ai_back[col]++;
            Ai[dst] = i;
            Ax[dst] = geo->arap.values[j];
        }
    }
    geo->arap.L = cholmod_analyze(geo->arap.A, &g_cholmod);
    cholmod_factorize(geo->arap.A, geo->arap.L, &g_cholmod);
    for (size_t i = 0; i < geo->triangles.size; i++) {
        Triangle tri = geo->triangles.data[i];
        vec3 p0, p1, p2, e1, e2, cross, n;
        glm_vec3_copy(geo->arap.originals[tri.a], p0);
        glm_vec3_copy(geo->arap.originals[tri.b], p1);
        glm_vec3_copy(geo->arap.originals[tri.c], p2);
        glm_vec3_sub(p1, p0, e1);
        glm_vec3_sub(p2, p0, e2);
        glm_vec3_cross(e1, e2, cross);
        float area = glm_vec3_norm(cross) * 0.5f;
        glm_vec3_normalize_to(cross, n);
        for (int j = 0; j < 3; j++) {
            VertexID vid = (j == 0) ? tri.a : (j == 1) ? tri.b : tri.c;
            glm_vec3_add(geo->arap.normals[vid], n, geo->arap.normals[vid]);
            geo->arap.areas[vid] += area / 3.0f;
        }
    }
    for (size_t i = 0; i < geo->vertices.size; i++)
        glm_vec3_normalize(geo->arap.normals[i]);
    #endif
}

void UnglueTriangle(TriangleID id) {
    Geometry* geo = RendererGeometry();
    Triangle t = *TriangleReference(id);
    VertexID vs[3] = { t.a, t.b, t.c };
    for (size_t i = 0; i < 3; i++) {
        Edge e = { vs[i], vs[(i + 1) % 3] };
        Edge alt = { e.b, e.a };
        Edge key = HASHMAP_EdgeGlue_has(&(geo->glue), e) ? e : alt;
        EdgeMeta* em = HASHMAP_EdgeGlue_ref(&(geo->glue), key);
        if (!em) continue;
        if (em->a == id) { em->a = em->b; em->b = (TriangleID)-1; }
        else if (em->b == id) em->b = (TriangleID)-1;
        if (em->a == (TriangleID)-1) {
            HASHMAP_EdgeGlue_remove(&(geo->glue), key);
            for (size_t j = 0; j < geo->edges.size; j++) {
                if (geo->edges.data[j].a == key.a && geo->edges.data[j].b == key.b) {
                    ARRLIST_Edge_remove(&(geo->edges), j);
                    break;
                }
            }
        }
    }
    for (size_t i = 0; i < geo->glue.capacity; i++) {
        if (geo->glue.entries[i].used != 1) continue;
        EdgeMeta* em = &(geo->glue.entries[i].value);
        if (em->a != (TriangleID)-1 && em->a > id) em->a--;
        if (em->b != (TriangleID)-1 && em->b > id) em->b--;
    }
}

void CleanDeformation() {
    CleanARAP();
    #ifndef NO_MESH_MANIPULATION_SUPPORT
    cholmod_finish(&g_cholmod);
    #endif
}

// registers the three edges of a triangle in the edge list and the edge -> triangles glue
void GlueTriangle(TriangleID id) {
    Geometry* geo = RendererGeometry();
    Triangle t = geo->triangles.data[id];
    VertexID vs[] = { t.a, t.b, t.c };
    for (size_t i = 0; i < 3; i++) {
        Edge e = { vs[i], vs[(i + 1) % 3] };
        Edge alternate = { e.b, e.a };
        Edge primed = HASHMAP_EdgeGlue_has(&(geo->glue), e) ? e : alternate;
        if (!HASHMAP_EdgeGlue_has(&(geo->glue), primed)) {
            HASHMAP_EdgeGlue_set(&(geo->glue), primed, (EdgeMeta){ id, (TriangleID)-1, 0.0f, { 0, 0, 0 } });
            ARRLIST_Edge_add(&(geo->edges), primed);
        } else {
            EdgeMeta em = HASHMAP_EdgeGlue_get(&(geo->glue), primed);
            em.b = id;
            HASHMAP_EdgeGlue_set(&(geo->glue), primed, em);
        }
    }
}

void RebuildConnectivity() {
    Geometry* geo = RendererGeometry();
    HASHMAP_EdgeGlue_clear(&(geo->glue));
    geo->glue.tombstones = 0;
    ARRLIST_Edge_clear(&(geo->edges));
    for (size_t id = 0; id < geo->triangles.size; id++) GlueTriangle((TriangleID)id);
}

void ReplaceLockRange(VertexID first, size_t removed, size_t inserted) {
    Geometry* geo = RendererGeometry();
    if (removed == 0 && inserted == 0) return;
    HASHMAP_Locks old = geo->locks;
    geo->locks = (HASHMAP_Locks){ 0 };
    for (size_t i = 0; i < old.capacity; i++) {
        if (old.entries[i].used != 1) continue;
        VertexID v = old.entries[i].key;
        if (v >= first && v < first + removed) continue;
        HASHMAP_Locks_set(&(geo->locks), v >= first + removed ? (VertexID)(v - removed + inserted) : v, old.entries[i].value);
    }
    EZ_FREE(old.entries);
}

void RemoveLockRange(VertexID first, size_t count) {
    if (count == 0) return;
    ReplaceLockRange(first, count, 0);
}

void LockVertex(VertexID vertex) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(vertex < geo->vertices.size, "Vertex does not exist for requested index");
    HASHMAP_Locks_set(&(geo->locks), vertex, TRUE);
    geo->vertices.data[vertex][3] = 1.0f;
    UpdateVertices();
    SavePose();
}

void UnlockVertex(VertexID vertex) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(vertex < geo->vertices.size, "Vertex does not exist for requested index");
    if (HASHMAP_Locks_has(&(geo->locks), vertex)) {
        HASHMAP_Locks_set(&(geo->locks), vertex, FALSE);
        geo->vertices.data[vertex][3] = 0.0f;
        UpdateVertices();
        SavePose();
    }
}

BOOL VertexLocked(VertexID vertex) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(vertex < geo->vertices.size, "Vertex does not exist for requested index");
    if (HASHMAP_Locks_has(&(geo->locks), vertex)) 
        return HASHMAP_Locks_get(&(geo->locks), vertex);
    return FALSE;
}

void SavePose() {
    ReconstructARAP();
}

void RigidDeform() {
    #ifndef NO_MESH_MANIPULATION_SUPPORT
    Geometry* geo = RendererGeometry();
    inline BOOL isunlocked(size_t i) { return geo->arap.v2f[i] != (size_t)-1; }
    inline void outer(vec3 a, vec3 b, mat3 result) {
        for (int col = 0; col < 3; col++) for (int row = 0; row < 3; row++) result[col][row] = a[row] * b[col];
    }
    for (size_t i = 0; i < geo->vertices.size; i++) {
        if (isunlocked(i)) glm_vec3_copy(geo->arap.originals[i], geo->vertices.data[i]);
        if (RendererCamera()->config.arap.style == 1) {
            glm_vec3_copy(geo->arap.normals[i], geo->arap.z[i]);
            glm_vec3_zero(geo->arap.u[i]);
        }
    }
    for (size_t i = 0; i < RendererCamera()->config.arap.iterations; i++) {
        // compute rotations
        for (size_t j = 0; j < geo->vertices.size; j++) {
            glm_mat3_zero(geo->arap.covariance[j]);
            glm_vec3_zero(geo->arap.b[j]);
        }
        for (size_t j = 0; j < geo->edges.size; j++) {
            Edge e = geo->edges.data[j];
            if (!isunlocked(e.a) && !isunlocked(e.b)) continue;
            EdgeMeta em = HASHMAP_EdgeGlue_get(&(geo->glue), e);
            vec3 xij;
            mat3 C;
            glm_vec3_sub(geo->vertices.data[e.a], geo->vertices.data[e.b], xij);
            outer(xij, em.pij, C);
            glm_mat3_scale(C, em.weight);
            if (isunlocked(e.a))Mat3Add(C, geo->arap.covariance[e.a], geo->arap.covariance[e.a]);
            if (isunlocked(e.b))Mat3Add(C, geo->arap.covariance[e.b], geo->arap.covariance[e.b]);
        }
        for (size_t j = 0; j < geo->vertices.size; j++) {
            if (!isunlocked(j)) continue;
            if (RendererCamera()->config.arap.style == 1) {
                vec3* z = &geo->arap.z[j];
                vec3* u = &geo->arap.u[j];
                vec3* n = &geo->arap.normals[j];
                float a = geo->arap.areas[j];
                float lambda = RendererCamera()->config.arap.cube_lambda;
                float rho = RendererCamera()->config.arap.cube_rho;
                for (size_t admm = 0; admm < RendererCamera()->config.arap.addm; admm++) {
                    vec3 z_minus_u;
                    glm_vec3_sub(*z, *u, z_minus_u);
                    mat3 S, aug, R;
                    glm_mat3_copy(geo->arap.covariance[j], S);
                    for (int col = 0; col < 3; col++)
                        for (int row = 0; row < 3; row++)
                            aug[col][row] = z_minus_u[row] * (*n)[col];
                    for (int col = 0; col < 3; col++)
                        for (int row = 0; row < 3; row++)
                            S[col][row] += (rho / 2.0f) * aug[col][row];
                    mat3 reg;
                    glm_mat3_copy(geo->arap.rotations[j], reg);
                    glm_mat3_scale(reg, 1e-6f);
                    for (int c = 0; c < 3; c++)
                        for (int r = 0; r < 3; r++)
                            S[c][r] += reg[c][r];
                    PolarDecompose(S, R);
                    glm_mat3_copy(R, geo->arap.rotations[j]);
                    vec3 Rn;
                    glm_mat3_mulv(R, *n, Rn);
                    float kappa = (lambda * a) / rho;
                    for (int k = 0; k < 3; k++) {
                        float val = Rn[k] + (*u)[k];
                        float sign = (val > 0.0f) ? 1.0f : (val < 0.0f) ? -1.0f : 0.0f;
                        (*z)[k] = sign * fmaxf(fabsf(val) - kappa, 0.0f);
                    }
                    for (int k = 0; k < 3; k++)
                        (*u)[k] += Rn[k] - (*z)[k];
                }
            } else {
                mat3 S, reg, R;
                glm_mat3_copy(geo->arap.covariance[j], S);
                glm_mat3_copy(geo->arap.rotations[j], reg);
                glm_mat3_scale(reg, 1e-6f);
                for (int c = 0; c < 3; c++) for (int r = 0; r < 3; r++) S[c][r] += reg[c][r];
                PolarDecompose(S, R);
                glm_mat3_copy(R, geo->arap.rotations[j]);
            }
        }

        // build RHS
        for (size_t j = 0; j < geo->edges.size; j++) {
            Edge e = geo->edges.data[j];
            EdgeMeta em = HASHMAP_EdgeGlue_get(&(geo->glue), e);
            vec3 ti = { 0 }, ri_pij = { 0 }, rj_pij = { 0 }, neg_pij = { 0 }, rot_contrib = { 0 }, locked_contrib = { 0 };
            glm_vec3_negate_to(em.pij, neg_pij);
            if (isunlocked(e.a)) glm_mat3_mulv(geo->arap.rotations[e.a], em.pij, ri_pij);
            if (isunlocked(e.b)) glm_mat3_mulv(geo->arap.rotations[e.b], em.pij, rj_pij);
            glm_vec3_add(ri_pij, rj_pij, ti);
            glm_vec3_scale(ti, 0.5f * em.weight, ti);
            if (isunlocked(e.a)) glm_vec3_add(geo->arap.b[e.a], ti, geo->arap.b[e.a]);
            glm_vec3_negate_to(ti, ti);
            if (isunlocked(e.b)) glm_vec3_add(geo->arap.b[e.b], ti, geo->arap.b[e.b]);
            if (!isunlocked(e.a) && isunlocked(e.b)) {
                glm_mat3_mulv(geo->arap.rotations[e.b], em.pij, rot_contrib);
                glm_vec3_scale(rot_contrib, -0.5f * em.weight, rot_contrib);
                glm_vec3_add(geo->arap.b[e.b], rot_contrib, geo->arap.b[e.b]);
                glm_vec3_scale(geo->vertices.data[e.a], em.weight, locked_contrib);
                glm_vec3_add(geo->arap.b[e.b], locked_contrib, geo->arap.b[e.b]);
            } else if (isunlocked(e.a) && !isunlocked(e.b)) {
                glm_mat3_mulv(geo->arap.rotations[e.a], neg_pij, rot_contrib);
                glm_vec3_scale(rot_contrib, -0.5f * em.weight, rot_contrib);
                glm_vec3_add(geo->arap.b[e.a], rot_contrib, geo->arap.b[e.a]);
                glm_vec3_scale(geo->vertices.data[e.b], em.weight, locked_contrib);
                glm_vec3_add(geo->arap.b[e.a], locked_contrib, geo->arap.b[e.a]);
            }
        }

        // solve
        int rows = geo->arap.L->n;
        cholmod_dense* b_dense = cholmod_allocate_dense(rows, 3, rows, CHOLMOD_REAL, &g_cholmod);
        double* b_ptr = (double*)b_dense->x;
        int free_idx = 0;
        for (size_t j = 0; j < geo->vertices.size; j++) {
            if (isunlocked(j)) {
                b_ptr[free_idx + 0*rows] = geo->arap.b[j][0];
                b_ptr[free_idx + 1*rows] = geo->arap.b[j][1];
                b_ptr[free_idx + 2*rows] = geo->arap.b[j][2];
                free_idx++;
            }
        }
        cholmod_dense* x_dense = cholmod_solve(CHOLMOD_A, geo->arap.L, b_dense, &g_cholmod);
        double* x_ptr = (double*)x_dense->x;
        free_idx = 0;
        for (size_t j = 0; j < geo->vertices.size; j++) {
            if (isunlocked(j)) {
                geo->vertices.data[j][0] = x_ptr[free_idx + 0*rows];
                geo->vertices.data[j][1] = x_ptr[free_idx + 1*rows];
                geo->vertices.data[j][2] = x_ptr[free_idx + 2*rows];
                free_idx++;
            }
        }
        cholmod_free_dense(&b_dense, &g_cholmod);
        cholmod_free_dense(&x_dense, &g_cholmod);
    }
    #endif
}
