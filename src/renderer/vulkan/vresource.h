#ifndef VRESOURCE_H
#define VRESOURCE_H

#include "renderer/vulkan/vstructs.h"

typedef uint32_t VulkanResourceHandle;
typedef void* VulkanResourceMapping;

DECLARE_ARRLIST(VulkanResourceHandle);

#define INVALID_RESOURCE ((VulkanResourceHandle)(-1))

VulkanResourceHandle RegisterUniformBuffer(const char* name, size_t size);

VulkanResourceHandle RegisterImageSampler3D(const char* name, size_t w, size_t l, size_t h);

VulkanResourceHandle RegisterStorageImage(const char* name, size_t w, size_t h, VulkanImageFormat format);

VulkanResourceHandle RegisterReadingImage(const char* name, size_t w, size_t h, VulkanImageFormat format);

VulkanResourceHandle RegisterWriteSingleSSBO(const char* name, size_t size);

VulkanResourceHandle RegisterSingleSSBO(const char* name, size_t size);

VulkanResourceHandle RegisterSSBOs(const char* name, size_t size);

VulkanResourceHandle RegisterReadSSBOs(const char* name, size_t size);

BOOL ResourceExists(const char* name);

VulkanResourceHandle FindResource(const char* name);

VulkanResourceMapping* FindResourceMappings(const char* name);

VulkanResourceMapping* ResourceMappings(VulkanResourceHandle handle);

VulkanDataBuffer* FindResourceBuffers(const char* name);

VulkanDataBuffer* ResourceBuffers(VulkanResourceHandle handle);

VulkanImage* FindResourceImages(const char* name);

VulkanImage* ResourceImages(VulkanResourceHandle handle);

VulkanImageSampler* FindResourceImageSampler(const char* name);

VulkanImageSampler* ResourceImageSampler(VulkanResourceHandle handle);

BOOL FindAndWriteUniformBuffer(const char* name, void* src, size_t frame);

void WriteUniformBuffer(VulkanResourceHandle handle, void* src, size_t frame);

BOOL FindAndWriteImageSampler3D(const char* name, void* src, size_t w, size_t l, size_t h);

void WriteImageSampler3D(VulkanResourceHandle handle, void* src, size_t w, size_t l, size_t h);

BOOL FindAndResizeImage(const char* name, size_t w, size_t h);

void ResizeImage(VulkanResourceHandle handle, size_t w, size_t h);

BOOL FindAndUpdateSingleSSBO(const char* name, void* src, size_t fill, size_t capacity);

void UpdateSingleSSBO(VulkanResourceHandle handle, void* src, size_t fill, size_t capacity);

BOOL FindAndResizeSingleSSBO(const char* name, size_t size);

void ResizeSingleSSBO(VulkanResourceHandle handle, size_t size);

BOOL FindAndResizeSSBOs(const char* name, size_t size);

void ResizeSSBOs(VulkanResourceHandle handle, size_t size);

BOOL FindAndBindUpdateSingleSSBO(const char* name, void** srcptr, SchrodingBool onupdate, SchrodingRef size, SchrodingRef maxsize, size_t stride);

void BindUpdateSingleSSBO(VulkanResourceHandle handle, void** srcptr, SchrodingBool onupdate, SchrodingRef size, SchrodingRef maxsize, size_t stride);

BOOL FindAndBindResizeSingleSSBO(const char* name, SchrodingBool onupdate, SchrodingRef size, size_t stride);

void BindResizeSingleSSBO(VulkanResourceHandle handle, SchrodingBool onupdate, SchrodingRef size, size_t stride);

BOOL FindAndBindWriteSampler3D(const char* name, void** srcptr, SchrodingBool onupdate, SchrodingRef w, SchrodingRef l, SchrodingRef h);

void BindWriteSampler3D(VulkanResourceHandle handle, void** srcptr, SchrodingBool onupdate, SchrodingRef w, SchrodingRef l, SchrodingRef h);

VulkanResourceMapping FindAndReadResource(const char* name);

VulkanResourceMapping ReadResource(VulkanResourceHandle handle);

void OpenResourceUpdates();

void CloseResourceUpdates();

void FlushTransferBarriers(VkCommandBuffer command);

void StageReadableBarriers(VkCommandBuffer command);

void OpenReadableResources();

void CloseReadableResources();

void SyncBoundResources();

VulkanBoundVariable GetResourceVariable(const char* name, VariableUsageType usage, size_t frame);

void DestroyVulkanResources();

#endif
