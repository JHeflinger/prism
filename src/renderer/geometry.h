#ifndef GEOMETRY_H
#define GEOMETRY_H

#include "renderer/vulkan/vstructs.h"

void CleanManifoldMesh(ManifoldMesh* manifold);

ManifoldMesh GenerateManifoldMesh(const ARRLIST_vec4 vertices, const ARRLIST_vec4 normals, const ARRLIST_Triangle triangles);

BOOL IsManifoldValid(const ManifoldMesh* manifold);

void EdgeFlip(ManifoldMesh* manifold, uint32_t edge);

void EdgeSplit(ManifoldMesh* manifold, uint32_t edge);

void EdgeCollapse(ManifoldMesh* manifold, uint32_t edge);

void DirectedEdgeCollapse(ManifoldMesh* manifold, uint32_t edge, vec3 position);

void SaveManifoldOBJ(const char* path, ManifoldMesh* manifold);

void ManifoldToMesh(const ManifoldMesh* manifold, ARRLIST_vec4* vertices, ARRLIST_Triangle* triangles);

void SerialSubdivide(ManifoldMesh* manifold);

void SerialSimplify(ManifoldMesh* manifold, size_t reduction);

void SerialFilter(ManifoldMesh* manifold, float smoothing);

void SerialRemesh(ManifoldMesh* manifold, float nudge);

BOOL MeshSubdivide(size_t mesh);

BOOL MeshSimplify(size_t mesh, size_t faces);

BOOL MeshRemesh(size_t mesh, float nudge);

BOOL MeshDisplace(size_t mesh, float amount);

BOOL MeshSmoothen(size_t mesh, float smoothing, uint32_t iterations);

BOOL MeshSmoothNormals(size_t mesh, float angle);

BOOL MeshFlatNormals(size_t mesh);

void CleanGeometryOperations();

#endif
