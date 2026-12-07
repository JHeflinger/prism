#include "vshaders.h"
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

static VulkanBoundVariable get_bound_variable(const char* name, size_t i, VariableUsageType usage) {
    if (strcmp(name, "OverlayUniformBufferObject") == 0) {
		return (VulkanBoundVariable) {
			UNIFORM_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.context.renderdata.ubos.overlay_objects[i].buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					FALSE,
					(void*)1
				}, 0.0f,
				sizeof(OverlayUniformBufferObject)
			}, usage
		};
	} else if (strcmp(name, "UniformBufferObject") == 0) {
		return (VulkanBoundVariable) {
			UNIFORM_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.context.renderdata.ubos.objects[i].buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					FALSE,
					(void*)1
				}, 0.0f,
				sizeof(UniformBufferObject)
			}, usage
		};
	} else if (strcmp(name, "GeometryUniformBufferObject") == 0) {
		return (VulkanBoundVariable) {
			UNIFORM_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.context.renderdata.ubos.geometry_objects[i].buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					FALSE,
					(void*)1
				}, 0.0f,
				sizeof(GeometryUniformBufferObject)
			}, usage
		};
	} else if (strcmp(name, "SimulationUniformBufferObject") == 0) {
		return (VulkanBoundVariable) {
			UNIFORM_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.context.renderdata.ubos.simulation_objects[i].buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					FALSE,
					(void*)1
				}, 0.0f,
				sizeof(SimulationUniformBufferObject)
			}, usage
		};
	} else if (strcmp(name, "densityImage") == 0) {
		return (VulkanBoundVariable) {
			IMAGE_SAMPLER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.fluid.density)
			},
			(SchrodingSize) { (SchrodingRef) { 0 }, 0, 0 }, usage
		};
	} else if (strcmp(name, "RayGeneratorSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.context.renderdata.ssbos[i].buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->pixels)
				}, 0.0f,
				sizeof(RayGenerator)
			}, usage
		};
	} else if (strcmp(name, "hdrImage") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_IMAGE,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.context.hdr[i].view)
			},
			(SchrodingSize) { (SchrodingRef) { 0 }, 0, 0 }, usage
		};
	} else if (strcmp(name, "gbufferImage") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_IMAGE,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.context.gbuffer[i].view)
			},
			(SchrodingSize) { (SchrodingRef) { 0 }, 0, 0 }, usage
		};
	} else if (strcmp(name, "denoiseImageA") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_IMAGE,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.context.denoise_a[i].view)
			},
			(SchrodingSize) { (SchrodingRef) { 0 }, 0, 0 }, usage
		};
	} else if (strcmp(name, "denoiseImageB") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_IMAGE,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.context.denoise_b[i].view)
			},
			(SchrodingSize) { (SchrodingRef) { 0 }, 0, 0 }, usage
		};
	} else if (strcmp(name, "outputImage") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_IMAGE,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.context.targets[i].view)
			},
			(SchrodingSize) { (SchrodingRef) { 0 }, 0, 0 }, usage
		};
	} else if (strcmp(name, "TriangleSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.triangles.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.triangles.size)
				}, 0.0f,
				sizeof(Triangle)
			}, usage
		};
	} else if (strcmp(name, "SplatSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.splats.transformed.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.splats.size)
				}, 0.0f,
				sizeof(GaussianSplat)
			}, usage
		};
	} else if (strcmp(name, "SplatSourceSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.splats.original.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.splats.size)
				}, 0.0f,
				sizeof(GaussianSplat)
			}, usage
		};
	} else if (strcmp(name, "EmissiveSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.emissives.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.emissives.size)
				}, 0.0f,
				sizeof(TriangleID)
			}, usage
		};
	} else if (strcmp(name, "EmissionAliasSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.aliases.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.aliases.size)
				}, 0.0f,
				sizeof(EmissionAlias)
			}, usage
		};
	} else if (strcmp(name, "MaterialSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.materials.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.materials.size)
				}, 0.0f,
				sizeof(SurfaceMaterial)
			}, usage
		};
	} else if (strcmp(name, "VertexSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.vertices.original.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.vertices.size)
				}, 0.0f,
				sizeof(vec4)
			}, usage
		};
	} else if (strcmp(name, "TransformedVertexSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.vertices.transformed.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.vertices.size)
				}, 0.0f,
				sizeof(vec4)
			}, usage
		};
	} else if (strcmp(name, "TransformsSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.transforms.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.meshes.size)
				}, 0.0f,
				sizeof(MeshDescriptor)
			}, usage
		};
	} else if (strcmp(name, "PoseSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.poses.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.poses.size)
				}, 0.0f,
				sizeof(mat4)
			}, usage
		};
	} else if (strcmp(name, "SkinSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.skins.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.skins.size)
				}, 0.0f,
				sizeof(VertexSkin)
			}, usage
		};
	} else if (strcmp(name, "WorkGroupOffsetSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.bvh.workoffsets.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
                    &(RawRendererRef()->geometry.mostprimitives)
				}, INVOCATION_GROUP_SIZE,
				sizeof(uint32_t) * 16
			}, usage
		};
	} else if (strcmp(name, "WorkGroupHistorySSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.bvh.workhistory.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
                    &(RawRendererRef()->geometry.mostprimitives)
				}, INVOCATION_GROUP_SIZE,
				sizeof(uint32_t) * 16
			}, usage
		};
	} else if (strcmp(name, "MortonSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.bvh.mortons.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
                    &(RawRendererRef()->geometry.mostprimitives)
				}, 0.0f,
				sizeof(uint32_t)
			}, usage
		};
	} else if (strcmp(name, "IndexSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.bvh.indices.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
                    &(RawRendererRef()->geometry.mostprimitives)
				}, 0.0f,
				sizeof(uint32_t)
			}, usage
		};
	} else if (strcmp(name, "MortonSwapSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.bvh.mortonswap.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
                    &(RawRendererRef()->geometry.mostprimitives)
				}, 0.0f,
				sizeof(uint32_t)
			}, usage
		};
	} else if (strcmp(name, "IndexSwapSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.bvh.indexswap.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
                    &(RawRendererRef()->geometry.mostprimitives)
				}, 0.0f,
				sizeof(uint32_t)
			}, usage
		};
	} else if (strcmp(name, "BoundingBoxSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.bvh.boundingboxes.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
                    &(RawRendererRef()->geometry.mostprimitives)
				}, 0.0f,
				sizeof(AxisAlignedBoundingBox)
			}, usage
		};
	} else if (strcmp(name, "TriangleMeshSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.bvh.meshlinks.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
                    &(RawRendererRef()->geometry.mostprimitives)
				}, 0.0f,
				sizeof(uint32_t)
			}, usage
		};
	} else if (strcmp(name, "BVHNodeSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.bvh.nodes.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
                    &(RawRendererRef()->geometry.maxprimitives)
				}, 0.0f,
				sizeof(BVHNode) * 2
			}, usage
		};
    } else if (strcmp(name, "FlatBVHNodeSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.bvh.flatnodes.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
                    &(RawRendererRef()->geometry.maxprimitives)
				}, 0.0f,
				sizeof(FlatBVHNode) * 2
			}, usage
		};
	} else if (strcmp(name, "BucketBaseSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.bvh.buckets.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					FALSE,
					(void*)16
				}, 0.0f,
				sizeof(uint32_t)
			}, usage
		};
	} else if (strcmp(name, "NormalSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.normals.original.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.normals.size)
				}, 0.0f,
				sizeof(vec4)
			}, usage
		};
	} else if (strcmp(name, "TransformedNormalSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.normals.transformed.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.normals.size)
				}, 0.0f,
				sizeof(vec4)
			}, usage
		};
	} else if (strcmp(name, "LightSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.lights.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.lights.size)
				}, 0.0f,
				sizeof(SceneLight)
			}, usage
		};
	} else if (strcmp(name, "SubsurfaceSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.gsss.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.gsss.size)
				}, 0.0f,
				sizeof(uint32_t)
			}, usage
		};
	} else if (strcmp(name, "UVSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.uvs.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.uvs.size)
				}, 0.0f,
				sizeof(vec2)
			}, usage
		};
	} else if (strcmp(name, "TextureSSBOIn") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.geometry.textures.buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					TRUE,
					&(RawRendererRef()->geometry.textures.size)
				}, 0.0f,
				sizeof(uint32_t)
			}, usage
		};
	} else if (strcmp(name, "OverlaySSBO") == 0) {
		return (VulkanBoundVariable) {
			STORAGE_BUFFER,
			(SchrodingRef) {
				TRUE,
				&(RawRendererRef()->vulkan.core.context.renderdata.overlay_ssbos[i].buffer)
			},
			(SchrodingSize) {
				(SchrodingRef) {
					FALSE,
					(void*)1
				}, 0.0f,
				sizeof(OverlaySSBO)
			}, usage
		};
	} else {
        for (size_t i = 0; i < RawRendererRef()->ebuffers.size; i++)
            if (strcmp(name, RawRendererRef()->ebuffers.data[i].bindname) == 0)
                return (VulkanBoundVariable) {
                    STORAGE_BUFFER,
                    (SchrodingRef) {
                        TRUE,
                        &(RawRendererRef()->ebuffers.data[i].vbuffer.buffer)
                    },
                    (SchrodingSize) {
                        (SchrodingRef) {
                            TRUE,
                            &(RawRendererRef()->ebuffers.data[i].size)
                        }, 0.0f,
                        sizeof(char)
                    }, usage
                };
    }
	logwarn("Unable to automatically identify source references of shader variable \"%s\"", name);
	return (VulkanBoundVariable){ 0 };
}

VulkanShader* GenerateShader(const char* readfile, const char* sourcefile) {
	VulkanShader* shader = EZ_ALLOC(1, sizeof(VulkanShader));
	shader->filename = sourcefile;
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
						ARRLIST_VulkanBoundVariable_add(&vbvs, get_bound_variable(identifier, i, usage));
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
