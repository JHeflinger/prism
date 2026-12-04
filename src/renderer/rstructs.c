#include "rstructs.h"
#include <easyhash.h>

uint64_t HashEdge(Edge edge) {
    return ez_hash_uint64_t(((uint64_t)edge.a << 32) | edge.b);
}

IMPL_ARRLIST(Edge);
IMPL_ARRLIST(TriangleID);
IMPL_ARRLIST(Triangle);
IMPL_ARRLIST(GaussianSplat);
IMPL_ARRLIST(SurfaceMaterial);
IMPL_ARRLIST(SceneLight);
IMPL_ARRLIST(ManifoldVertex);
IMPL_ARRLIST(ManifoldEdge);
IMPL_ARRLIST(ManifoldFace);
IMPL_ARRLIST(ManifoldHalfEdge);
IMPL_ARRLIST(FluidSource);
IMPL_ARRLIST(FluidForce);
IMPL_ARR_ARRLIST(vec4);
IMPL_ARR_ARRLIST(vec3);
IMPL_ARR_ARRLIST(vec2);
IMPL_HASHMAP(VertexID, BOOL, Locks, ez_hash_uint32_t);
IMPL_HASHMAP(Edge, EdgeMeta, EdgeGlue, HashEdge);
IMPL_HASHMAP(Edge, uint32_t, EdgeIndex, HashEdge);
IMPL_ARR_ARRLIST(mat4);
IMPL_ARRLIST(MeshDescriptor);
IMPL_ARRLIST(Skeleton);
IMPL_ARRLIST(Animation);
IMPL_ARRLIST(BoneChannel);
IMPL_ARRLIST(QuatKey);
IMPL_ARRLIST(Vec3Key);
IMPL_ARRLIST(MeshAnimation);
IMPL_ARRLIST(VertexSkin);
IMPL_ARRLIST(SceneCamera);
IMPL_ARRLIST(EmissionAlias);
