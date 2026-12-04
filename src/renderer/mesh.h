#ifndef MESH_H
#define MESH_H

#include "renderer/vulkan/vstructs.h"

size_t NumMeshes();

MeshDescriptor* MeshReference(size_t index);

char** MeshNameReference(size_t index);

void SubmitMeshDescriptor(MeshDescriptor md, const char* name);

void ClearMeshDescriptors();

void UpdateObjectTransform(size_t i);

void UpdateMeshes();

size_t FindMeshFromTriangle(TriangleID tid);

BOOL FindTriangleTransform(TriangleID tid, mat4 dest);

BOOL FindVertexTransform(VertexID vid, mat4 dest);

BOOL DeleteMesh(size_t id);

BOOL MeshIsolated(size_t id);

void UpdateMeshBounds(size_t id);

BOOL ReplaceMeshGeometry(size_t id, const vec4* vertices, size_t nv, const Triangle* triangles, size_t nt);

BOOL ReplaceMeshNormals(size_t id, const vec3* normals, size_t nn, const uint32_t* corners);

#endif
