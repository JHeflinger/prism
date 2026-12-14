#include "shader.h"
#include "renderer/vulkan/vshaders.h"
#include "renderer/renderer.h"
#include <util/logger.h>

void RegisterShader(const char* name, const char* srcpath, const char* compiledpath) {
    Renderer* r = RawRendererRef();
    if (IsShaderRegistered(name)) {
        logerror("The shader \"%s\" has already been registered, unable to register again!", name);
        return;
    }
    vkDeviceWaitIdle(RawRendererRef()->vulkan.core.general.interface);
    ARRLIST_VulkanShaderPtr_add(&(r->shaders.contents), GenerateShader(srcpath, compiledpath));
    HASHMAP_ShaderMap_set(&(r->shaders.mapping), name, r->shaders.contents.size - 1);
    // TODO: destroy descriptors
    // TODO: iinitialize descriptors
}

void RegisterNativeShader(const char* name) {
    char srcpath[1024] = { 0 };
    char compilepath[1024] = { 0 };
    snprintf(srcpath, sizeof(srcpath), "expanded/%s.comp", name);
    snprintf(compilepath, sizeof(compilepath), "shaders/%s.comp.spv", name);
    RegisterShader(name, srcpath, compilepath);
}

BOOL IsShaderRegistered(const char* name) {
    return HASHMAP_ShaderMap_has((&RawRendererRef()->shaders.mapping), name);
}

size_t ShaderHandle(const char* name) {
    if (!IsShaderRegistered(name)) {
        logerror("The shader \"%s\" is not registered, cannot retrieve handle!", name);
        return (size_t)-1;
    }
    return HASHMAP_ShaderMap_get(&(RawRendererRef()->shaders.mapping), name);
}

VulkanShader* ShaderRef(size_t handle) {
    Renderer* r = RawRendererRef();
    EZ_ASSERT(handle < r->shaders.contents.size, "Invalid shader handle detected: \"%lu\"", handle);
    return r->shaders.contents.data[handle];
}

VulkanShader* FindShaderRef(const char* name) {
    if (!IsShaderRegistered(name)) {
        logerror("Unable to find shader \"%s\"", name);
        return NULL;
    }
    return ShaderRef(ShaderHandle(name));
}

void UnregisterShaders() {
    Renderer* r = RawRendererRef();
    HASHMAP_ShaderMap_clear(&(r->shaders.mapping));
    for (size_t i = 0; i < r->shaders.contents.size; i++) {
        for (size_t j = 0; j < CPUSWAP_LENGTH; j++) {
            ARRLIST_VulkanBoundVariable_clear(&(r->shaders.contents.data[i]->variables[j]));
        }
        EZ_FREE(r->shaders.contents.data[i]);
    }
    ARRLIST_VulkanShaderPtr_clear(&(r->shaders.contents));
}
