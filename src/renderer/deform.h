#ifndef DEFORM_H
#define DEFORM_H

#include "renderer/vulkan/vstructs.h"

void InitializeDeformation();

void CleanDeformation();

void GlueTriangle(TriangleID id);

void UnglueTriangle(TriangleID id);

void RebuildConnectivity();

void ReplaceLockRange(VertexID first, size_t removed, size_t inserted);

void RemoveLockRange(VertexID first, size_t count);

void LockVertex(VertexID vertex);

void UnlockVertex(VertexID vertex);

BOOL VertexLocked(VertexID vertex);

void SavePose();

void RigidDeform();

#endif
