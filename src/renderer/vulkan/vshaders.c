#include "vshaders.h"
#include "renderer/vulkan/vresource.h"
#include "renderer/renderer.h"
#include <easymemory.h>
#include <easyobjects.h>
#include <util/logger.h>

static char* last_relevant_word(char* str, int len) {
	for (int i = len - 1; i >= 0; i--) {
		if (str[i] == ' ') {
			if (!((str[i + 1] >= 'A' && str[i + 1] <= 'Z') ||
				(str[i + 1] >= 'a' && str[i + 1] <= 'z'))) {
				continue;
			} else {
				return str + i + 1;
			}
		}
	}
	return str;
}

static BOOL is_alphanumeric(char c) {
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

VulkanShader* GenerateShader(const char* readfile, const char* sourcefile) {
	VulkanShader* shader = EZ_ALLOC(1, sizeof(VulkanShader));
    EZ_ASSERT(strlen(sourcefile) < MAX_SHADER_FILE_NAME, "shader source file \"%s\" name too big!", sourcefile);
    strcpy(shader->filename, sourcefile);
	FILE* f = fopen(readfile, "r");
	if (f) {
		char line[512] = { 0 };
		int linecount = 0;
		int num_vars = 0;
		ARRLIST_int indices = { 0 };
		ARRLIST_VulkanBoundVariable vbvs = { 0 };
		while (fgets(line, sizeof(line), f)) {
			linecount++;
			int linelen = strlen(line);
			if (linelen >= 512) 
				logwarn("Abnormally long line length detected on line %d in shader %s, this may have adverse effects on shader parsing", linecount, readfile);
			char* bindstr = strstr(line, "layout(binding");
			if (!bindstr) bindstr = strstr(line, "layout (binding");
			if (bindstr) {
				int ind = 0;
				while (bindstr[ind] != '\0') {
					if (bindstr[ind] >= '0' && bindstr[ind] <= '9') break;
					ind++;
				}
				if (bindstr[ind] != '\0') {
					char numbuff[64] = { 0 };
					int buffind = 0;
					while (bindstr[ind] >= '0' && bindstr[ind] <= '9') {
						numbuff[buffind] = bindstr[ind];
						buffind++;
						ind++;
					}
					ARRLIST_int_add(&indices, atoi(numbuff));
					char* identifier = last_relevant_word(line, linelen);
                    VariableUsageType usage = READ_WRITE;
                    if (strstr(line, "readonly")) usage = READ_ONLY;
                    else if (strstr(line, "writeonly")) usage = WRITE_ONLY;
					ind = 0;
					while (identifier[ind] != '\0') {
						if (!is_alphanumeric(identifier[ind])) identifier[ind] = '\0';
						ind++;
					}
					for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
						ARRLIST_VulkanBoundVariable_add(&vbvs, GetResourceVariable(identifier, usage, i));
					}
					num_vars++;
				} else {
					logwarn("Unable to detect a binding on line %d: %s", linecount, bindstr);
				}
			}
		}
		for (int i = 0; i < num_vars; i++) {
			size_t index = 0;
			BOOL found = FALSE;
			for (size_t k = 0; k < indices.size; k++) {
				if (indices.data[k] == i) {
					index = k;
					found = TRUE;
					break;
				}
			}
			if (!found) {
				logerror("Shader \"%s\" bind group is missing index %d", readfile, i);	
			}
			for (size_t j = 0; j < CPUSWAP_LENGTH; j++) {
				ARRLIST_VulkanBoundVariable_add(&(shader->variables[j]), vbvs.data[index*CPUSWAP_LENGTH + j]);
			} 
		}
		ARRLIST_int_clear(&indices);
		ARRLIST_VulkanBoundVariable_clear(&vbvs);
	} else {
		logerror("Shader cannot load invalid file - unable to read file %s", readfile);
		return NULL;
	}
	fclose(f);
	return shader;
}

void RegisterShader(const char* name, const char* srcpath, const char* compiledpath) {
    Renderer* r = RawRendererRef();
    if (IsShaderRegistered(name)) {
        logerror("The shader \"%s\" has already been registered, unable to register again!", name);
        return;
    }
    vkDeviceWaitIdle(RawRendererRef()->vulkan.core.general.interface);
    ARRLIST_VulkanShaderPtr_add(&(r->shaders.contents), GenerateShader(srcpath, compiledpath));
    HASHMAP_ResourceMap_set(&(r->shaders.mapping), MakeResourceName(name), r->shaders.contents.size - 1);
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
    return HASHMAP_ResourceMap_has((&RawRendererRef()->shaders.mapping), MakeResourceName(name));
}

size_t ShaderHandle(const char* name) {
    if (!IsShaderRegistered(name)) {
        logerror("The shader \"%s\" is not registered, cannot retrieve handle!", name);
        return (size_t)-1;
    }
    return HASHMAP_ResourceMap_get(&(RawRendererRef()->shaders.mapping), MakeResourceName(name));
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
    HASHMAP_ResourceMap_clear(&(r->shaders.mapping));
    for (size_t i = 0; i < r->shaders.contents.size; i++) {
        for (size_t j = 0; j < CPUSWAP_LENGTH; j++) {
            ARRLIST_VulkanBoundVariable_clear(&(r->shaders.contents.data[i]->variables[j]));
        }
        EZ_FREE(r->shaders.contents.data[i]);
    }
    ARRLIST_VulkanShaderPtr_clear(&(r->shaders.contents));
}
