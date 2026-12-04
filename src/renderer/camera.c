#include "camera.h"
#include "renderer/renderer.h"
#include "ui/panels/edit.h"
#include <util/logger.h>

SceneCamera* RendererCamera() {
    Geometry* geo = RendererGeometry();
    return &(geo->cameras.data[geo->primarycamera]);
}

SceneCamera* GetCamera(size_t cid) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(cid < geo->cameras.size, "Invalid camera ID detected");
    return &(geo->cameras.data[cid]);
}

SceneCamera DefaultCamera() {
    SceneCamera sc = { 0 };
    sc.config.whitepoint = 20.0f;
    sc.config.gamma = 2.2f;
    sc.config.maxbounces = 10;
    sc.config.maxsssbounces = 32;
    sc.config.multiplier = 1;
    sc.config.direct = FALSE;
    sc.config.grid = TRUE;
    sc.config.async = TRUE;
    sc.config.showdof = FALSE;
    sc.config.directonly = FALSE;
    sc.config.scenelighting = TRUE;
    sc.config.scenelightingonly = FALSE;
    sc.config.scenelightshadows = TRUE;
    sc.config.spectral = FALSE;
    sc.config.screenspace = FALSE;
    sc.config.splatshadows = TRUE;
    sc.config.splatocclusion = TRUE;
    sc.config.wireframe = TRUE;
    sc.config.normals = TRUE;
    sc.config.reset = FALSE;
    sc.config.denoise = FALSE;
    sc.config.gsssenabled = TRUE;
    sc.config.exitsss = TRUE;
    sc.config.denoiseiterations = 4;
    sc.config.denoisecolor = 4.0f;
    sc.config.denoisenormal = 64.0f;
    sc.config.denoisedepth = 3.0f;
    sc.config.debug = DEBUG_NONE;
    sc.config.flags = PREVIEW_PIPELINE_FLAGS;
    sc.config.arap.iterations = 10;
    sc.config.arap.style = 0;

    sc.config.arap.cube_lambda = 0.5f;
    sc.config.arap.cube_rho = 1e-4f;
    sc.config.arap.addm = 5;
    sc.config.resolution = (Vector2){ 1600, 900 };
    sc.core = (SimpleCamera){
        { 0.0f, 2.133f, 2.11f },
        { 0.0f, 0.0f, 0.0f },
        { 0.0f, 1.0f, 0.0f },
        90.0f, 0.0f, 0.0f,
        FALSE, 4.0f
    };
    return sc;
}

void FitCamera() {
    Geometry* geo = RendererGeometry();
    vec3 min, max;
    if (RendererCamera()->config.flags & FLUID_SHADER_FLAG) {
        min[0] = -(float)(geo->fluid.width) * 0.5f;
        min[1] = -(float)(geo->fluid.height) * 0.5f;
        min[2] = -(float)(geo->fluid.length) * 0.5f;
        max[0] = (float)(geo->fluid.width) * 0.5f;
        max[1] = (float)(geo->fluid.height) * 0.5f;
        max[2] = (float)(geo->fluid.length) * 0.5f;
    } else {
        glm_vec3_copy(geo->bounds.min, min);
        glm_vec3_copy(geo->bounds.max, max);
    }
    if (min[0] >= max[0]) return;
    vec3 l2p;
    SimpleCamera camera = RendererCamera()->core;
    glm_vec3_sub(camera.position, camera.look, l2p);
    glm_vec3_normalize(l2p);
    vec3 extend, min2o, newo;
    glm_vec3_sub(max, min, extend);
    glm_vec3_scale(extend, 0.5f, min2o);
    glm_vec3_add(min2o, min, newo);
    float width = glm_vec3_norm(extend);
    glm_vec3_copy(newo, camera.look);
    glm_vec3_scale(l2p, width, l2p);
    glm_vec3_add(l2p, newo, camera.position);
    RendererCamera()->core = camera;
}

void ReorientCamera() {
    for (int i = 0; i < 3; i++) {
        float sign = RendererCamera()->core.up[i] > 0 ? 1.0f : (RendererCamera()->core.up[i] < 0 ? -1.0f : 0.0f);
        RendererCamera()->core.look[i] += sign*1e-6f;
    }
    RendererCamera()->core.up[0] = 0;
    RendererCamera()->core.up[1] = 1;
    RendererCamera()->core.up[2] = 0;
}

size_t SubmitCamera(SceneCamera camera) {
    Geometry* geo = RendererGeometry();
    char buf[MAX_CAMERA_NAME_SIZE] = { 0 };
    sprintf(buf, "Camera #%d", (int)geo->cameras.size);
    return SubmitNamedCamera(camera, buf);
}

size_t SubmitNamedCamera(SceneCamera camera, const char* name) {
    Geometry* geo = RendererGeometry();
    ARRLIST_SceneCamera_add(&(geo->cameras), camera);
    char* b = EZ_ALLOC(MAX_CAMERA_NAME_SIZE + 1, sizeof(char));
    strncpy(b, name, MAX_CAMERA_NAME_SIZE);
    ARRLIST_DynamicString_add(&(geo->cameranames), b);
    return geo->cameras.size - 1;
}

void SetCamera(size_t cid) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(cid < geo->cameras.size, "Invalid camera ID detected");
    geo->primarycamera = cid;
}

size_t PrimaryCameraID() {
    Geometry* geo = RendererGeometry();
    return geo->primarycamera;
}

char* CameraName(size_t cid) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(cid < geo->cameras.size, "Invalid camera ID detected");
    return geo->cameranames.data[cid];
}

char** CameraNameReference(size_t cid) {
    Geometry* geo = RendererGeometry();
    return &(geo->cameranames.data[cid]);
}

void ClearCameras() {
    Geometry* geo = RendererGeometry();
    ARRLIST_SceneCamera_clear(&(geo->cameras));
    for (size_t i = 0; i < geo->cameranames.size; i++)
        EZ_FREE(geo->cameranames.data[i]);
    ARRLIST_DynamicString_clear(&(geo->cameranames));
}

size_t NumCameras() {
    Geometry* geo = RendererGeometry();
    return geo->cameras.size;
}

BOOL DeleteCamera(size_t id) {
    Geometry* geo = RendererGeometry();
    EZ_ASSERT(id < geo->cameras.size, "Cannot delete a non-existant camera");
    if (id == 0) {
        logerror("Cannot delete camera - there must be at least one camera to view the scene");
        return FALSE;
    }
    EZ_FREE(geo->cameranames.data[id]);
    ARRLIST_DynamicString_remove(&(geo->cameranames), id);
    ARRLIST_SceneCamera_remove(&(geo->cameras), id);
    FixDeleteEditTarget(EDIT_CAMERA, id);
    if (PrimaryCameraID() == id) SetCamera(0);
    return TRUE;
}
