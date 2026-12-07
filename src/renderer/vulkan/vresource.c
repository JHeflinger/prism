#include "vresource.h"
#include <easyobjects.h>
#include <easyhash.h>

typedef struct {

} AbstractedResource;

DECLARE_ARRLIST(AbstractedResource);
DECLARE_HASHMAP(const char*, uint32_t, ResourceMap);
IMPL_ARRLIST(AbstractedResource);
IMPL_HASHMAP(const char*, uint32_t, ResourceMap, ez_hash_string);

static HASHMAP_ResourceMap g_resource_mapping = { 0 };
static ARRLIST_AbstractedResource g_resources = { 0 };

VulkanResourceHandle RegisterUniformBuffer(const char* name, size_t size) {

}

BOOL ResourceExists(const char* name) {

}

VulkanResourceHandle FindResource(const char* name) {

}

VulkanResourceMapping FindResouceMapping(const char* name) {

}

VulkanResourceMapping ResourceMapping(VulkanResourceHandle handle) {

}

void DestroyVulkanResources() {

}
