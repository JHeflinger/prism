#include "vresource.h"
#include "renderer/vulkan/vstructs.h"
#include "renderer/vulkan/vutils.h"
#include "renderer/renderer.h"
#include <util/logger.h>
#include <easyobjects.h>
#include <easyhash.h>

typedef struct {
    VulkanResourceType type;
    VulkanDataBuffer buffers[CPUSWAP_LENGTH];
    VulkanResourceMapping mapped[CPUSWAP_LENGTH];
} AbstractedResource;

DECLARE_ARRLIST(AbstractedResource);
DECLARE_HASHMAP(const char*, uint32_t, ResourceMap);
IMPL_ARRLIST(AbstractedResource);
IMPL_HASHMAP(const char*, uint32_t, ResourceMap, ez_hash_string);

static HASHMAP_ResourceMap g_resource_mapping = { 0 };
static ARRLIST_AbstractedResource g_resources = { 0 };

VulkanResourceHandle RegisterUniformBuffer(const char* name, size_t size) {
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
    ARRLIST_AbstractedResource_add(&g_resources, ar);
    return g_resources.size - 1;
}

BOOL ResourceExists(const char* name) {
    return HASHMAP_ResourceMap_has(&g_resource_mapping, name);
}

VulkanResourceHandle FindResource(const char* name) {
    if (ResourceExists(name)) {
        return HASHMAP_ResourceMap_get(&g_resource_mapping, name);
    }
    logerror("Unable to find resource \"%s\" - are you sure it has been registered?", name);
    return INVALID_RESOURCE;
}

VulkanResourceMapping* FindResouceMappings(const char* name) {
    if (!ResourceExists(name)) {
        logerror("Unable to find mapping for resource \"%s\" - are you sure it has been registered?", name);
        return NULL;
    }
    return ResourceMappings(FindResource(name));
}

VulkanResourceMapping* ResourceMappings(VulkanResourceHandle handle) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(g_resources.data[handle].type == UNIFORM_BUFFER, "Only uniform buffers have mappings available, \"%u\" is not a uniform buffer!", handle);
    return ARRLIST_AbstractedResource_get(&g_resources, handle).mapped;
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
}
