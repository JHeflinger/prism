#include "vshaders.h"
#include "renderer/vulkan/vresource.h"
#include "renderer/vulkan/vutils.h"
#include "renderer/framecapture.h"
#include "renderer/renderer.h"
#include <easyobjects.h>
#include <easymemory.h>
#include <easyfile.h>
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

static VulkanShader* GenerateShader(const char* readfile, const char* sourcefile) {
	VulkanShader* shader = EZ_ALLOC(1, sizeof(VulkanShader));
    EZ_ASSERT(strlen(sourcefile) < MAX_SHADER_FILE_NAME, "shader source file \"%s\" name too big!", sourcefile);

    // analyze content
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

    // generate descriptors
    {
        size_t vars = shader->variables[0].size;
        VkDescriptorPoolSize* poolSizes = EZ_ALLOC(vars, sizeof(VkDescriptorPoolSize));
        VkDescriptorSetLayoutBinding* bindings = EZ_ALLOC(vars, sizeof(VkDescriptorSetLayoutBinding));
        for (size_t j = 0; j < vars; j++) {
            bindings[j].binding = j;
            bindings[j].descriptorType = (VkDescriptorType)(shader->variables[0].data[j].type);
            bindings[j].descriptorCount = 1;
            bindings[j].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            poolSizes[j].type = (VkDescriptorType)(shader->variables[0].data[j].type);
            poolSizes[j].descriptorCount = CPUSWAP_LENGTH;
        }
        VkDescriptorSetLayoutCreateInfo layoutInfo = { 0 };
        layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        layoutInfo.bindingCount = vars;
        layoutInfo.pBindings = bindings;
        VkResult result = vkCreateDescriptorSetLayout(
            RawRendererRef()->vulkan.core.general.interface,
            &layoutInfo, NULL, &(shader->descriptors.layout));
        if (result != VK_SUCCESS) {
            EZ_FATAL("Failed to create descriptor set layout!");
            return NULL;
        }
        VkDescriptorPoolCreateInfo poolInfo = { 0 };
        poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.poolSizeCount = vars;
        poolInfo.pPoolSizes = poolSizes;
        poolInfo.maxSets = CPUSWAP_LENGTH;
        result = vkCreateDescriptorPool(
            RawRendererRef()->vulkan.core.general.interface,
            &poolInfo, NULL, &(shader->descriptors.pool));
        if (result != VK_SUCCESS) {
            EZ_FATAL("Failed to create descriptor pool!");
            return NULL;
        }
        VkDescriptorSetLayout layouts[CPUSWAP_LENGTH];
        for (size_t k = 0; k < CPUSWAP_LENGTH; k++) layouts[k] = shader->descriptors.layout;
        VkDescriptorSetAllocateInfo allocInfo = { 0 };
        allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocInfo.descriptorPool = shader->descriptors.pool;
        allocInfo.descriptorSetCount = CPUSWAP_LENGTH;
        allocInfo.pSetLayouts = layouts;
        result = vkAllocateDescriptorSets(
            RawRendererRef()->vulkan.core.general.interface,
            &allocInfo, shader->descriptors.sets);
        if (result != VK_SUCCESS) {
            EZ_FATAL("Failed to create descriptor sets!");
            return NULL;
        }
        EZ_FREE(poolSizes);
        EZ_FREE(bindings);
    }

    // generate pipeline objects
    {
        ez_File* shadercode = ez_load_file(shader->filename);
        VkShaderModule shadermodule = VUTIL_CreateShader(shadercode);
        ez_free_file(shadercode);
        VkPipelineShaderStageCreateInfo createInfo = { 0 };
        createInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        createInfo.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        createInfo.module = shadermodule;
        createInfo.pName = "main";
        VkPushConstantRange pushRange = { 0 };
        pushRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        pushRange.offset = 0;
        pushRange.size = sizeof(VulkanPushConstants);
        VkPipelineLayoutCreateInfo layoutInfo = { 0 };
        layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &(shader->descriptors.layout);
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &pushRange;
        VkResult result = vkCreatePipelineLayout(
            RawRendererRef()->vulkan.core.general.interface,
            &(layoutInfo), NULL, &(shader->pipe.layout));
        if (result != VK_SUCCESS) {
            EZ_FATAL("Failed to create pipeline layout!");
            return NULL;
        }
        VkComputePipelineCreateInfo pipelineInfo = { 0 };
        pipelineInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        pipelineInfo.layout = shader->pipe.layout;
        pipelineInfo.flags = FrameCapturePipelineFlags();
        pipelineInfo.stage = createInfo;

        result = vkCreateComputePipelines(
            RawRendererRef()->vulkan.core.general.interface,
            VK_NULL_HANDLE, 1, &pipelineInfo, NULL, &(shader->pipe.pipeline));
        if (result != VK_SUCCESS) {
            EZ_FATAL("Failed to create pipeline!");
            return NULL;
        }
	    vkDestroyShaderModule(RawRendererRef()->vulkan.core.general.interface, shadermodule, NULL);
    }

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
    RefreshShader(r->shaders.contents.size - 1);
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
        vkDestroyDescriptorPool(RawRendererRef()->vulkan.core.general.interface, r->shaders.contents.data[i]->descriptors.pool, NULL);
        vkDestroyDescriptorSetLayout(RawRendererRef()->vulkan.core.general.interface, r->shaders.contents.data[i]->descriptors.layout, NULL);
        vkDestroyPipeline(RawRendererRef()->vulkan.core.general.interface, r->shaders.contents.data[i]->pipe.pipeline, NULL);
        vkDestroyPipelineLayout(RawRendererRef()->vulkan.core.general.interface, r->shaders.contents.data[i]->pipe.layout, NULL);
        EZ_FREE(r->shaders.contents.data[i]);
    }
    ARRLIST_VulkanShaderPtr_clear(&(r->shaders.contents));
}

BOOL FindAndRefreshShader(const char* name) {
    if (!IsShaderRegistered(name)) {
        logerror("Unable to find shader \"%s\"", name);
        return FALSE;
    }
    RefreshShader(ShaderHandle(name));
    return TRUE;
}

void RefreshShader(size_t handle) {
    VulkanShader* shader = ShaderRef(handle);
    size_t vars = shader->variables[0].size;
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        VkDescriptorBufferInfo* bufferInfos = EZ_ALLOC(vars, sizeof(VkDescriptorBufferInfo));
        VkDescriptorImageInfo* imageInfos = EZ_ALLOC(vars, sizeof(VkDescriptorImageInfo));
        VkWriteDescriptorSet* descriptorWrites = EZ_ALLOC(vars, sizeof(VkWriteDescriptorSet));
        for (size_t k = 0; k < vars; k++) {
            VulkanBoundVariable var = shader->variables[i].data[k];
            descriptorWrites[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            descriptorWrites[k].dstSet = shader->descriptors.sets[i];
            descriptorWrites[k].dstBinding = k;
            descriptorWrites[k].dstArrayElement = 0;
            descriptorWrites[k].descriptorType = (VkDescriptorType)var.type;
            descriptorWrites[k].descriptorCount = 1;
            if (var.type == STORAGE_IMAGE) {
                imageInfos[k].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
                imageInfos[k].imageView = var.data.reference ? *((VkImageView*)var.data.value) : (VkImageView)var.data.value;
                descriptorWrites[k].pImageInfo = &(imageInfos[k]);
            } else if (var.type == IMAGE_SAMPLER) {
                VulkanImageSampler* vis = (VulkanImageSampler*)(var.data.value);
                imageInfos[k].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                imageInfos[k].imageView = vis->image.view;
                imageInfos[k].sampler = vis->sampler;
                descriptorWrites[k].pImageInfo = &(imageInfos[k]);
            } else {
                bufferInfos[k].buffer = var.data.reference ? *((VkBuffer*)var.data.value) : (VkBuffer)var.data.value;
                bufferInfos[k].offset = 0;
                bufferInfos[k].range = VK_WHOLE_SIZE;
                descriptorWrites[k].pBufferInfo = &(bufferInfos[k]);
            }
        }
        vkUpdateDescriptorSets(RawRendererRef()->vulkan.core.general.interface, vars, descriptorWrites, 0, NULL);
        EZ_FREE(bufferInfos);
        EZ_FREE(imageInfos);
        EZ_FREE(descriptorWrites);
    }
}

void RefreshAllShaders() {
    for (size_t i = 0; i < RawRendererRef()->shaders.contents.size; i++)
        RefreshShader(i);
}
