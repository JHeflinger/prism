#include "vstructs.h"
#include <easyhash.h>

IMPL_ARRLIST(VulkanResourceHandle);
IMPL_ARRLIST_NAMED(VulkanShaderPtr, VulkanShader*);
IMPL_ARRLIST(VulkanBoundVariable);
IMPL_HASHMAP(const char*, size_t, ShaderMap, ez_hash_string);
IMPL_ARRLIST(ShaderPass);
IMPL_ARRLIST(ShaderBatch);
