#ifndef GEOMETRY_H
#define GEOMETRY_H

#include "renderer/vulkan/vstructs.h"

BOOL MeshSubdivide(size_t mesh);

BOOL MeshSimplify(size_t mesh, size_t faces);

BOOL MeshRemesh(size_t mesh, float nudge);

BOOL MeshDisplace(size_t mesh, float amount);

BOOL MeshSmoothen(size_t mesh, float smoothing, uint32_t iterations);

BOOL MeshSmoothNormals(size_t mesh, float angle);

BOOL MeshFlatNormals(size_t mesh);

void CleanGeometryOperations();

#endif
