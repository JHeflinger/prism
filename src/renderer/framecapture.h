#ifndef FRAMECAPTURE_H
#define FRAMECAPTURE_H

#include "renderer/vulkan/vstructs.h"
#include <easyobjects.h>
#include <easybool.h>
#include <stdint.h>

#define SNAPSHOT_MAX_FRAMES 600
#define SNAPSHOT_MAX_PASSES 512
#define SNAPSHOT_KEY 64
#define SNAPSHOT_TEXT 160

typedef struct {
    char key[SNAPSHOT_KEY];
    char value[SNAPSHOT_TEXT];
} SnapshotField;
DECLARE_ARRLIST(SnapshotField);

typedef struct {
    char name[SNAPSHOT_KEY];
    uint32_t type;
    uint32_t access;
    uint64_t bytes;
} SnapshotResource;
DECLARE_ARRLIST(SnapshotResource);

typedef struct {
    char name[SNAPSHOT_KEY];
    ARRLIST_SnapshotResource resources;
    ARRLIST_SnapshotField stats;
} SnapshotShader;
DECLARE_ARRLIST(SnapshotShader);

typedef struct {
    uint32_t shader;
    uint32_t batch;
    uint32_t index;
    uint32_t order;
    uint32_t threads;
    uint32_t groups;
    uint32_t push;
    uint32_t constants[4];
    uint32_t timed;
    double start_ms;
    double end_ms;
    uint32_t has_invocations;
    uint64_t invocations;
    double barrier_before_ms;
} SnapshotPass;
DECLARE_ARRLIST(SnapshotPass);

typedef struct {
    uint64_t frame;
    double cpu_frame_ms;
    double cpu_record_ms;
    double gpu_ms;
    double total_ms;
    double gpu_start_ms;
    double idle_before_ms;
    double acquire_ms;
    double barrier_ms;
    double readback_ms;
    uint32_t barriers;
    uint32_t batches;
    uint32_t recompiled;
    uint32_t bvh_rebuild;
    uint32_t pathtracing;
    uint32_t width;
    uint32_t height;
    uint64_t accumulation;
    uint64_t triangles;
    uint64_t vertices;
    uint64_t splats;
    uint64_t meshes;
    uint64_t lights;
    uint64_t emissives;
    uint64_t textures;
    uint64_t cpu_memory;
    uint64_t gpu_memory;
    ARRLIST_SnapshotPass passes;
} SnapshotFrame;
DECLARE_ARRLIST(SnapshotFrame);

typedef struct {
    char source[SNAPSHOT_TEXT];
    BOOL serialized;
    ARRLIST_SnapshotField device;
    ARRLIST_SnapshotField settings;
    ARRLIST_SnapshotShader shaders;
    ARRLIST_SnapshotFrame frames;
} Snapshot;

void* FrameCapturePrepareDevice(VkPhysicalDevice gpu, uint32_t queue_family, VkPhysicalDeviceFeatures* features, ARRLIST_StaticString* extensions);

void FrameCaptureInitialize();

VkPipelineCreateFlags FrameCapturePipelineFlags();

void FrameCaptureShutdown();

void FrameCaptureRecordBegin(VkCommandBuffer command, RenderGraph* graph, BOOL recompiled);

BOOL FrameCaptureSerializing();

void FrameCaptureRecordPassBegin(VkCommandBuffer command, size_t batch, size_t index, ShaderPass* pass);

void FrameCaptureRecordPassEnd(VkCommandBuffer command);

void FrameCaptureRecordEnd(VkCommandBuffer command);

void FrameCaptureResolve(size_t slot);

BOOL FrameCaptureSupported();

const char* FrameCaptureUnsupportedReason();

BOOL FrameCaptureInvocationsSupported();

BOOL FrameCaptureShaderStatsSupported();

void FrameCaptureStart(uint32_t frames, BOOL serialize);

void FrameCaptureCancel();

BOOL FrameCaptureActive();

uint32_t FrameCaptureRequested();

uint32_t FrameCaptureCollected();

Snapshot* FrameCaptureCurrent();

void FrameCaptureClear();

BOOL FrameCaptureExport(const char* path);

BOOL FrameCaptureImport(const char* path);

#endif
