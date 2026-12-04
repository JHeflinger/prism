#ifndef RENDERER_H
#define RENDERER_H

#include "renderer/vulkan/vstructs.h"

Renderer* RawRendererRef();

PipelineFlags GetPipelineFlags();

void SetPipelineFlags(PipelineFlags flags);

void SetViewportSlice(size_t w, size_t h);

void OverrideResolution(size_t x, size_t y);

BOOL ResizeRenderer(size_t width, size_t height);

void InitializeRenderer();

void DestroyRenderer();

SceneCamera* RendererCamera();

SceneCamera* GetCamera(size_t cid);

SceneCamera DefaultCamera();

void FitCamera();

void ReorientCamera();

void GetVertex(size_t index, vec3 out);

float* VertexReference(VertexID vertex);

void SubmitVertex(vec3 vertex);

void ClearVertices();

void LockVertex(VertexID vertex);

void UnlockVertex(VertexID vertex);

BOOL VertexLocked(VertexID vertex);

void SubmitNormal(vec3 normal);

float* NormalReference(VertexID normal);

void ClearNormals();

void SubmitUV(vec2 uv);

float* UVReference(uint32_t uv);

void ClearUVs();

TriangleID SubmitTriangle(Triangle triangle);

void ClearTriangles();

LightID SubmitLight(SceneLight light);

LightID SubmitNamedLight(SceneLight light, const char* name);

char* LightName(LightID lid);

char** LightNameReference(LightID lid);

void ClearLights();

MaterialID SubmitMaterial(SurfaceMaterial material);

MaterialID SubmitNamedMaterial(SurfaceMaterial material, const char* name);

char* MaterialName(MaterialID mid);

char** MaterialNameReference(MaterialID mid);

void ClearMaterials();

size_t SubmitCamera(SceneCamera camera);

size_t SubmitNamedCamera(SceneCamera camera, const char* name);

void SetCamera(size_t cid);

size_t PrimaryCameraID();

char* CameraName(size_t cid);

char** CameraNameReference(size_t cid);

void ClearCameras();

void Render();

void Draw(float x, float y, float w, float h);

float RenderTime();

size_t NumNormals();

size_t NumUVs();

size_t NumVertices();

size_t NumTriangles();

size_t NumMaterials();

size_t NumCameras();

size_t NumEmissives();

void UpdateNormals();

void UpdateUVs();

void UpdateVertices();

SurfaceMaterial* MaterialReference(size_t index);

void UpdateMaterials();

size_t NumLights();

SceneLight* LightReference(size_t index);

void UpdateLights();

Vector2 RenderResolution();

RendererConfig* RenderConfig();

Geometry* RendererGeometry();

float RenderFrameTime();

Triangle* TriangleReference(size_t index);

void UpdateTriangles();

void SavePose();

void RigidDeform();

void UpdateSimulation();

void StepSimulation();

void ClearSimulation();

void ConfigureSimulation(size_t w, size_t h, size_t l, float dt);

void RestartSimulation();

size_t NumForces();

FluidForce* ForceReference(size_t index);

char** ForceNameReference(size_t index);

size_t NumSources();

FluidSource* SourceReference(size_t index);

char** SourceNameReference(size_t index);

void SubmitForce(FluidForce force, const char* name);

void SubmitSource(FluidSource source, const char* name);

size_t NumMeshes();

MeshDescriptor* MeshReference(size_t index);

char** MeshNameReference(size_t index);

void SubmitMeshDescriptor(MeshDescriptor md, const char* name);

void ClearMeshDescriptors();

void UpdateObjectTransform(size_t i);

void UpdateMeshes();

size_t SubmitRig(size_t meshid, const Skeleton* skeleton);

BOOL DeleteRig(size_t meshid);

void SubmitAnimation(size_t meshid, Skeleton skeleton, Animation animation);

void SubmitVertexSkin(VertexSkin skin);

size_t NumSkins();

size_t NumAnimations();

MeshAnimation* AnimationReference(size_t animid);

void SwitchAnimation(MeshAnimation* anim, size_t newind);

void ClearAnimations();

void UpdateSkins();

void UpdatePoses();

void SaveViewportRender(const char* filepath);

void SaveRender(const char* filepath);

Image RenderToImage();

BOOL CaptureRender(uint8_t* rgba);

char* GPUModel();

void PollGPUCache(BOOL init);

size_t GPUHeapCount();

size_t GPUHeapUsage(size_t i);

size_t GPUHeapBudget(size_t i);

const char* GPUHeapType(size_t i);

void SubmitExternalShader(const char* location, const char* binary, size_t invocations);

ShaderBuffer* CreateExternalBuffer(const char* bindname, size_t size);

void UpdateShaderBuffer(ShaderBuffer* buffer);

void ClearScene(BOOL hard);

void ClearSplats();

size_t NumSplats();

void SubmitSplat(GaussianSplat splat);

GaussianSplat* SplatReference(uint32_t sid);

void UpdateSplats();

BOOL SubmitSplatMeshDescriptor(size_t start, size_t count, const char* name);

size_t FindMeshFromSplat(uint32_t sid);

void UpdateEmissives();

void RefreshEmissives();

size_t FindMeshFromTriangle(TriangleID tid);

BOOL FindTriangleTransform(TriangleID tid, mat4 dest);

BOOL FindVertexTransform(VertexID vid, mat4 dest);

BOOL DeleteMaterial(MaterialID id);

BOOL DeleteLight(LightID id);

BOOL DeleteTriangle(TriangleID id);

BOOL DeleteVertex(VertexID id);

BOOL DeleteMesh(size_t id);

BOOL MeshIsolated(size_t id);

void UpdateMeshBounds(size_t id);

BOOL ReplaceMeshGeometry(size_t id, const vec4* vertices, size_t nv, const Triangle* triangles, size_t nt);

BOOL ReplaceMeshNormals(size_t id, const vec3* normals, size_t nn, const uint32_t* corners);

BOOL DeleteCamera(size_t id);

RendererStats GetRenderStats();

void ResetAccumulation();

size_t RenderVarianceSamples();

float RenderVariance();

float RenderNoise();

BOOL RenderConverged(float threshold);

#endif
