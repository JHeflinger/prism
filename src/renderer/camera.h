#ifndef CAMERA_H
#define CAMERA_H

#include "renderer/vulkan/vstructs.h"

// scene cameras: the camera list, the active camera and framing helpers

SceneCamera* RendererCamera();

SceneCamera* GetCamera(size_t cid);

SceneCamera DefaultCamera();

void FitCamera();

void ResetCamera();

size_t SubmitCamera(SceneCamera camera);

size_t SubmitNamedCamera(SceneCamera camera, const char* name);

void SetCamera(size_t cid);

size_t PrimaryCameraID();

char* CameraName(size_t cid);

char** CameraNameReference(size_t cid);

void ClearCameras();

size_t NumCameras();

BOOL DeleteCamera(size_t id);

#endif
