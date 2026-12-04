#ifndef PRIMITIVE_H
#define PRIMITIVE_H

#include "renderer/vulkan/vstructs.h"

// raw geometry buffers: vertices, normals, uvs and triangles

float* VertexReference(VertexID vertex);

void SubmitVertex(vec3 vertex);

void ClearVertices();

void SubmitNormal(vec3 normal);

float* NormalReference(VertexID normal);

void ClearNormals();

void SubmitUV(vec2 uv);

float* UVReference(uint32_t uv);

void ClearUVs();

TriangleID SubmitTriangle(Triangle triangle);

void ClearTriangles();

size_t NumNormals();

size_t NumUVs();

size_t NumVertices();

size_t NumTriangles();

void UpdateNormals();

void UpdateUVs();

void UpdateVertices();

Triangle* TriangleReference(size_t index);

void UpdateTriangles();

BOOL DeleteTriangle(TriangleID id);

BOOL DeleteVertex(VertexID id);

#endif
