#ifndef VSTRUCTS_H
#define VSTRUCTS_H

#include "renderer/rstructs.h"

typedef struct {
    VkImage image;
    VkImageView view;
    VkDeviceMemory memory;
} VulkanImage;

typedef struct {
    Schrodingnum graphics;
    Schrodingnum transfer;
} VulkanFamilyGroup;

typedef struct {
    VkFence fences[CPUSWAP_LENGTH];
} VulkanSyncro;

typedef struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
} VulkanDataBuffer;

typedef struct {
    VkQueue queue;
    VkCommandPool pool;
    VkCommandBuffer commands[CPUSWAP_LENGTH];
    size_t index;
    VkSemaphore semaphore;
    uint64_t signal;
    uint32_t pending;
    VulkanDataBuffer staging;
    void* mapped;
    VkDeviceSize size;
    VkDeviceSize offset;
} VulkanTransfer;

typedef struct {
    alignas(16) vec3 look;
    alignas(16) vec3 position;
    alignas(16) vec3 up;
    alignas(16) vec3 u;
    alignas(16) vec3 v;
    alignas(16) vec3 w;
    alignas(8) vec2 viewport;
    alignas(4) uint32_t triangles;
    alignas(4) uint32_t splats;
    alignas(4) uint32_t emissives;
    alignas(4) uint32_t lights;
    alignas(4) uint32_t samples;
	alignas(4) uint32_t seed;
    alignas(4) uint32_t grid;
    alignas(4) uint32_t reset;
    alignas(4) uint32_t direct;
    alignas(4) uint32_t directonly;
    alignas(4) uint32_t showdof;
    alignas(4) uint32_t normals;
    alignas(4) uint32_t scenelighting;
    alignas(4) uint32_t scenelightingonly;
    alignas(4) uint32_t scenelightshadows;
    alignas(4) uint32_t debugmode;
    alignas(4) uint32_t maxbounces;
    alignas(4) uint32_t maxsssbounces;
    alignas(4) uint32_t spectral;
    alignas(4) uint32_t screenspace;
    alignas(4) uint32_t splatshadows;
    alignas(4) float fov;
    alignas(4) float width;
    alignas(4) float height;
    alignas(4) float swap;
	alignas(4) float frametime;
    alignas(4) float whitepoint;
    alignas(4) float gamma;
    alignas(4) float aperature;
    alignas(4) float focus;
    alignas(4) uint32_t ortho;
    alignas(4) float orthosize;
    alignas(4) uint32_t denoise;
    alignas(4) uint32_t denoisepasses;
    alignas(4) float denoisecolor;
    alignas(4) float denoisenormal;
    alignas(4) float denoisedepth;
    alignas(4) uint32_t splatocclusion;
    alignas(4) uint32_t sssplats;
    alignas(4) uint32_t sssexitlight;
    alignas(4) uint32_t meshes;
} UniformBufferObject;

typedef struct {
    alignas(16) vec3 minBB;
    alignas(16) vec3 maxBB;
} GeometryUniformBufferObject;

typedef struct {
    alignas(16) vec3 minBB;
    alignas(16) vec3 maxBB;
    alignas(4) uint32_t style;
} SimulationUniformBufferObject;

typedef struct {
    alignas(4) uint32_t mouse_x;
    alignas(4) uint32_t mouse_y;
	alignas(4) uint32_t image_width;
	alignas(4) uint32_t image_height;
	alignas(4) uint32_t single_selected_tid;
	alignas(4) uint32_t single_selected_vid;
	alignas(4) uint32_t divisor;
    alignas(4) uint32_t mode;
    alignas(4) uint32_t wireframe;
    alignas(4) uint32_t single_selected_lid;
    alignas(4) uint32_t light_base;
    alignas(4) uint32_t light_count;
    alignas(4) uint32_t hovered_tstart;
    alignas(4) uint32_t hovered_tend;
    alignas(4) uint32_t hovered_sstart;
    alignas(4) uint32_t hovered_send;
    alignas(4) uint32_t selected_tstart;
    alignas(4) uint32_t selected_tend;
    alignas(4) uint32_t selected_sstart;
    alignas(4) uint32_t selected_send;
    alignas(4) uint32_t camera_base;
    alignas(4) uint32_t camera_count;
    alignas(4) uint32_t primary_cid;
    alignas(4) uint32_t single_selected_cid;
    alignas(16) vec4 camera_glyphs[MAX_CAMERA_GLYPHS * 4]; // per camera: [0] position + tan(half fov x), [1] u + aspect, [2] v + ortho flag, [3] w
    alignas(4) uint32_t weight_bone;
    alignas(4) uint32_t weight_tstart;
    alignas(4) uint32_t weight_tend;
    alignas(4) uint32_t weight_vstart;
    alignas(4) uint32_t weight_skinstart;
} OverlayUniformBufferObject;

typedef struct {
	alignas(4) TriangleID hovered_tid;
    alignas(8) vec2 vertex_position;
    alignas(8) vec2 selected_vertex_position;
    alignas(4) uint32_t variance_bits;
    alignas(4) uint32_t noise_bits;
    alignas(4) uint32_t variance_pixels;
} OverlaySSBO;
_Static_assert(offsetof(OverlaySSBO, variance_bits) == 24, "OverlaySSBO must match the std430 layout in shaders/shared.import");

typedef struct {
    alignas(4) uint32_t elements;
    alignas(4) uint32_t bitstart;
    alignas(4) uint32_t update;
    alignas(4) uint32_t unused;
} VulkanPushConstants;

typedef struct {
    VulkanDataBuffer objects[CPUSWAP_LENGTH];
    VulkanDataBuffer overlay_objects[CPUSWAP_LENGTH];
    VulkanDataBuffer geometry_objects[CPUSWAP_LENGTH];
    VulkanDataBuffer simulation_objects[CPUSWAP_LENGTH];
    void* mapped[CPUSWAP_LENGTH];
    void* overlay_mapped[CPUSWAP_LENGTH];
    void* geometry_mapped[CPUSWAP_LENGTH];
    void* simulation_mapped[CPUSWAP_LENGTH];
} UBOArray;

typedef struct {
    VkDebugUtilsMessengerEXT messenger;
    VkInstance instance;
    VkPhysicalDevice gpu;
    VkDevice interface;
	char gpuname[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
} VulkanGeneral;

typedef struct {
    VkPipeline* pipeline;
    VkPipelineLayout* layout;
} VulkanPipeline;

typedef struct {
    VkCommandPool pool;
    VkCommandBuffer commands[CPUSWAP_LENGTH];
} VulkanCommands;

typedef struct {
    VkDescriptorPool pool;
    VkDescriptorSet sets[CPUSWAP_LENGTH];
    VkDescriptorSetLayout layout;
} VulkanDescriptors;

typedef struct {
    VulkanSyncro syncro;
    VulkanCommands commands;
    VkQueue queue;
    VkSemaphore semaphore;
    uint64_t signal;
} VulkanScheduler;

typedef struct {
    VulkanDescriptors* descriptors;
    UBOArray ubos;
    VulkanDataBuffer ssbos[CPUSWAP_LENGTH];
	VulkanDataBuffer overlay_ssbos[CPUSWAP_LENGTH];
    VulkanDataBuffer overlay_bridge[CPUSWAP_LENGTH];
    void* overlay_mapped[CPUSWAP_LENGTH];
} VulkanRenderData;

typedef struct {
    VulkanPipeline pipeline;
    VulkanRenderData renderdata;
    VulkanImage hdr[CPUSWAP_LENGTH];
    VulkanImage targets[CPUSWAP_LENGTH];
    VulkanImage gbuffer[CPUSWAP_LENGTH];
    VulkanImage denoise_a[CPUSWAP_LENGTH];
    VulkanImage denoise_b[CPUSWAP_LENGTH];
} VulkanRenderContext;

typedef struct {
    VulkanDataBuffer mortons;
    VulkanDataBuffer workhistory;
    VulkanDataBuffer workoffsets;
    VulkanDataBuffer indices;
    VulkanDataBuffer mortonswap;
    VulkanDataBuffer indexswap;
    VulkanDataBuffer boundingboxes;
    VulkanDataBuffer nodes;
    VulkanDataBuffer flatnodes;
    VulkanDataBuffer buckets;
    VulkanDataBuffer meshlinks;
} VulkanBVH;

typedef struct {
    VulkanImage image;
    VkSampler sampler;
} VulkanImageSampler;

typedef struct {
    VulkanImageSampler density;
} VulkanFluidSimulation;

typedef struct {
    VulkanDataBuffer original;
    VulkanDataBuffer transformed;
} VulkanTransformables;

typedef struct {
    VulkanDataBuffer original;
    VulkanDataBuffer transformed;
} VulkanSplats;

typedef struct {
    VulkanBVH bvh;
    VulkanTransformables normals;
    VulkanTransformables vertices;
    VulkanDataBuffer uvs;
    VulkanDataBuffer triangles;
    VulkanSplats splats;
    VulkanDataBuffer emissives;
    VulkanDataBuffer aliases;
    VulkanDataBuffer materials;
    VulkanDataBuffer lights;
    VulkanFluidSimulation fluid;
    VulkanDataBuffer transforms;
    VulkanDataBuffer poses;
    VulkanDataBuffer skins;
    VulkanDataBuffer gsss;
    VulkanDataBuffer textures;
} VulkanGeometry;

typedef struct {
    VulkanImage image;
} VulkanTarget;

typedef enum {
	UNIFORM_BUFFER = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
	STORAGE_BUFFER = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
	STORAGE_IMAGE = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
    IMAGE_SAMPLER = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
} VulkanResourceType;

typedef enum {
    READ_WRITE = 0,
    READ_ONLY,
    WRITE_ONLY
} VariableUsageType;

typedef struct {
	BOOL reference;
	void* value;
} SchrodingRef;

typedef struct {
	SchrodingRef count;
    float reduction;
	size_t size;
} SchrodingSize;

typedef struct {
	VulkanResourceType type;
	SchrodingRef data;
	SchrodingSize size;
    VariableUsageType usage;
} VulkanBoundVariable;

DECLARE_ARRLIST(VulkanBoundVariable);

typedef struct {
	const char* filename;
	ARRLIST_VulkanBoundVariable variables[CPUSWAP_LENGTH];
} VulkanShader;

DECLARE_ARRLIST_NAMED(VulkanShaderPtr, VulkanShader*);

typedef struct {
    VulkanGeneral general;
	ARRLIST_VulkanShaderPtr shaders;
    VulkanGeometry geometry;
    VulkanRenderContext context;
    VulkanDataBuffer bridge[CPUSWAP_LENGTH];
    VulkanScheduler scheduler;
    VulkanTarget target;
    VulkanTransfer transfer;
} VulkanCore;

typedef struct {
    ARRLIST_StaticString required;
    ARRLIST_StaticString device;
} VulkanExtensionData;

typedef struct {
    VulkanExtensionData extensions;
    ARRLIST_StaticString validation;
} VulkanMetadata;

typedef struct {
    VulkanCore core;
    VulkanMetadata metadata;
} VulkanObject;

typedef struct {
    StaticString location;
    StaticString binary;
    size_t invocations;
} ShaderLocation;
DECLARE_ARRLIST(ShaderLocation);

typedef struct {
    void* data;
    size_t size;
    VulkanDataBuffer vbuffer;
    size_t vbuffersize;
    const char* bindname;
    BOOL update;
} ShaderBuffer;
DECLARE_ARRLIST(ShaderBuffer);

DECLARE_HASHMAP(const char*, size_t, ShaderMap);

typedef struct {
    HASHMAP_ShaderMap mapping;
    ARRLIST_VulkanShaderPtr contents;
} ShaderRegistry;

typedef struct {
    ARRLIST_ShaderLocation externals;
    ARRLIST_ShaderBuffer ebuffers;
    RendererStats stats;
    VulkanObject vulkan;
    CPUSwap swapchain;
    Vector2 dimensions;
    size_t pixels;
    Geometry geometry;
    Vector2 viewport;
    ShaderRegistry shaders;
} Renderer;

#endif
