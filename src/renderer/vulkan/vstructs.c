#include "vstructs.h"
#include <easyhash.h>

static uint64_t HashResourceName(ResourceName rn) { return ez_hash_string(rn.name); }

IMPL_ARRLIST(VulkanResourceHandle);
IMPL_ARRLIST_NAMED(VulkanShaderPtr, VulkanShader*);
IMPL_ARRLIST(VulkanBoundVariable);
IMPL_HASHMAP(ResourceName, uint32_t, ResourceMap, HashResourceName);
IMPL_ARRLIST(ShaderPass);
IMPL_ARRLIST(ShaderBatch);

ResourceName MakeResourceName(const char* name) {
    ResourceName rn = { 0 };
    EZ_ASSERT(strlen(name) < MAX_RESOURCE_NAME, "Resource name \"%s\" is longer than %d characters", name, MAX_RESOURCE_NAME - 1);
    strncpy(rn.name, name, MAX_RESOURCE_NAME - 1);
    return rn;
}
