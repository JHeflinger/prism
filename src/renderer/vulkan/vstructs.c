#include "vstructs.h"
#include <easyhash.h>

IMPL_ARRLIST_NAMED(VulkanShaderPtr, VulkanShader*);
IMPL_ARRLIST(VulkanBoundVariable);
IMPL_HASHMAP(const char*, size_t, ShaderMap, ez_hash_string);
