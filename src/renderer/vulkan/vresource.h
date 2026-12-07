#ifndef VRESOURCE_H
#define VRESOURCE_H

#include <easybool.h>
#include <stdint.h>
#include <stddef.h>

typedef uint32_t VulkanResourceHandle;
typedef void* VulkanResourceMapping;

VulkanResourceHandle RegisterUniformBuffer(const char* name, size_t size);

BOOL ResourceExists(const char* name);

VulkanResourceHandle FindResource(const char* name);

VulkanResourceMapping FindResouceMapping(const char* name);

VulkanResourceMapping ResourceMapping(VulkanResourceHandle handle);

void DestroyVulkanResources();

#endif
