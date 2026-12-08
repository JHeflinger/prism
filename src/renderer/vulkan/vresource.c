#include "vresource.h"
#include "renderer/vulkan/vutils.h"
#include "renderer/renderer.h"
#include <util/logger.h>
#include <easyobjects.h>
#include <easyhash.h>

#define MAX_RESOURCE_NAME 64

typedef struct {
    char name[MAX_RESOURCE_NAME];
} ResourceName; // this exists so hashmap doesn't compare pointers

typedef struct {
    VulkanResourceType type;
    VulkanDataBuffer buffers[CPUSWAP_LENGTH];
    VulkanResourceMapping mapped[CPUSWAP_LENGTH];
    size_t size;
} AbstractedResource;

DECLARE_ARRLIST(AbstractedResource);
IMPL_ARRLIST(AbstractedResource);

static ResourceName MakeResourceName(const char* name) {
    ResourceName rn = { 0 };
    EZ_ASSERT(strlen(name) < MAX_RESOURCE_NAME, "Resource name \"%s\" is longer than %d characters", name, MAX_RESOURCE_NAME - 1);
    strncpy(rn.name, name, MAX_RESOURCE_NAME - 1);
    return rn;
}

static uint64_t HashResourceName(ResourceName rn) {
    return ez_hash_string(rn.name);
}

DECLARE_HASHMAP(ResourceName, uint32_t, ResourceMap);
IMPL_HASHMAP(ResourceName, uint32_t, ResourceMap, HashResourceName);

static HASHMAP_ResourceMap g_resource_mapping = { 0 };
static ARRLIST_AbstractedResource g_resources = { 0 };

VulkanResourceHandle RegisterUniformBuffer(const char* name, size_t size) {
    EZ_ASSERT(size != 0, "Cannot register \"%s\" - nozero-size uniform buffers allowed", name);
    if (ResourceExists(name)) {
        logerror("Unable to register uniform buffer \"%s\" - a resource has already been registered under that name!", name);
        return FindResource(name);
    }
    AbstractedResource ar = { 0 };
    ar.type = UNIFORM_BUFFER;
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        VUTIL_CreateBuffer(
            size, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &(ar.buffers[i]));
        vkMapMemory(
            RawRendererRef()->vulkan.core.general.interface,
            ar.buffers[i].memory,
            0, size, 0, &(ar.mapped[i]));
    }
    ar.size = size;
    ARRLIST_AbstractedResource_add(&g_resources, ar);
    HASHMAP_ResourceMap_set(&g_resource_mapping, MakeResourceName(name), g_resources.size - 1);
    return g_resources.size - 1;
}

BOOL ResourceExists(const char* name) {
    return HASHMAP_ResourceMap_has(&g_resource_mapping, MakeResourceName(name));
}

VulkanResourceHandle FindResource(const char* name) {
    if (ResourceExists(name)) {
        return HASHMAP_ResourceMap_get(&g_resource_mapping, MakeResourceName(name));
    }
    logerror("Unable to find resource \"%s\" - are you sure it has been registered?", name);
    return INVALID_RESOURCE;
}

VulkanResourceMapping* FindResourceMappings(const char* name) {
    if (!ResourceExists(name)) {
        logerror("Unable to find mapping for resource \"%s\" - are you sure it has been registered?", name);
        return NULL;
    }
    return ResourceMappings(FindResource(name));
}

VulkanResourceMapping* ResourceMappings(VulkanResourceHandle handle) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(g_resources.data[handle].type == UNIFORM_BUFFER, "Only uniform buffers have mappings available, \"%u\" is not a uniform buffer!", handle);
    return g_resources.data[handle].mapped;
}

VulkanDataBuffer* FindResourceBuffers(const char* name) {
    if (!ResourceExists(name)) {
        logerror("Unable to find buffers for resource \"%s\" - are you sure it has been registered?", name);
        return NULL;
    }
    return ResourceBuffers(FindResource(name));
}

VulkanDataBuffer* ResourceBuffers(VulkanResourceHandle handle) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    return g_resources.data[handle].buffers;
}

BOOL FindAndWriteUniformBuffer(const char* name, void* src, size_t frame) {
    if (!ResourceExists(name)) {
        logerror("Unable to find buffers for resource \"%s\" - are you sure it has been registered?", name);
        return FALSE;
    }
    WriteUniformBuffer(FindResource(name), src, frame);
    return TRUE;
}

void WriteUniformBuffer(VulkanResourceHandle handle, void* src, size_t frame) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(frame < CPUSWAP_LENGTH, "Invalid frame: %d, cannot write to a frame past the existing ones in flight: %d", (int)frame, CPUSWAP_LENGTH);
    memcpy(ResourceMappings(handle)[frame], src, g_resources.data[handle].size);
}

void DestroyVulkanResources() {
    for (size_t i = 0; i < g_resources.size; i++) {
        AbstractedResource ar = g_resources.data[i];
        for (size_t j = 0; j < CPUSWAP_LENGTH; j++) {
            switch (ar.type) {
                case UNIFORM_BUFFER: {
                    VUTIL_DestroyBuffer(ar.buffers[j]);
                } break;
                default: break;
            }
        }
    }
    ARRLIST_AbstractedResource_clear(&g_resources);
    HASHMAP_ResourceMap_clear(&g_resource_mapping);
    EZ_INFO("cleaned");
}
