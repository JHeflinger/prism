#include "vcore.h"
#include "renderer/vulkan/vresource.h"
#include "renderer/vulkan/vshaders.h"
#include "renderer/vulkan/vutils.h"
#include "renderer/renderer.h"
#include "renderer/framecapture.h"
#include <util/logger.h>
#include <GLFW/glfw3.h>

static BOOL CreateVulkanResources() {
    // register resources
    RegisterUniformBuffer("UniformBufferObject", sizeof(UniformBufferObject));
    RegisterUniformBuffer("OverlayUniformBufferObject", sizeof(OverlayUniformBufferObject));
    RegisterUniformBuffer("GeometryUniformBufferObject", sizeof(GeometryUniformBufferObject));
    RegisterUniformBuffer("SimulationUniformBufferObject", sizeof(SimulationUniformBufferObject));
    RegisterStorageImage("hdrImage", RawRendererRef()->dimensions.x, RawRendererRef()->dimensions.y, RGBASF32IMAGE);
    RegisterStorageImage("gbufferImage", RawRendererRef()->dimensions.x, RawRendererRef()->dimensions.y, RGBASF32IMAGE);
    RegisterStorageImage("denoiseImageA", RawRendererRef()->dimensions.x, RawRendererRef()->dimensions.y, RGBASF16IMAGE);
    RegisterStorageImage("denoiseImageB", RawRendererRef()->dimensions.x, RawRendererRef()->dimensions.y, RGBASF16IMAGE);
    RegisterReadingImage("outputImage", RawRendererRef()->dimensions.x, RawRendererRef()->dimensions.y, RGBAUN8IMAGE);
    RegisterWriteSingleSSBO("TransformsSSBOIn", 0);
    RegisterWriteSingleSSBO("TriangleSSBOIn", 0);
    RegisterWriteSingleSSBO("NormalSSBOIn", 0);
    RegisterWriteSingleSSBO("UVSSBOIn", 0);
    RegisterWriteSingleSSBO("VertexSSBOIn", 0);
    RegisterWriteSingleSSBO("SplatSourceSSBOIn", 0);
    RegisterWriteSingleSSBO("MaterialSSBOIn", 0);
    RegisterWriteSingleSSBO("LightSSBOIn", 0);
    RegisterWriteSingleSSBO("SkinSSBOIn", 0);
    RegisterWriteSingleSSBO("PoseSSBOIn", 0);
    RegisterWriteSingleSSBO("EmissiveSSBOIn", 0);
    RegisterWriteSingleSSBO("EmissionAliasSSBOIn", 0);
    RegisterWriteSingleSSBO("TextureSSBOIn", 0);
    RegisterWriteSingleSSBO("SubsurfaceSSBOIn", 0);
    RegisterSingleSSBO("TransformedNormalSSBOIn", 0);
    RegisterSingleSSBO("TransformedVertexSSBOIn", 0);
    RegisterSingleSSBO("SubsurfacePosedSSBOIn", 0);
    RegisterSingleSSBO("SplatSSBOIn", 0);
    RegisterSingleSSBO("WorkGroupHistorySSBOIn", 0);
    RegisterSingleSSBO("WorkGroupOffsetSSBOIn", 0);
    RegisterSingleSSBO("MortonSSBOIn", 0);
    RegisterSingleSSBO("IndexSSBOIn", 0);
    RegisterSingleSSBO("MortonSwapSSBOIn", 0);
    RegisterSingleSSBO("IndexSwapSSBOIn", 0);
    RegisterSingleSSBO("BoundingBoxSSBOIn", 0);
    RegisterSingleSSBO("BVHNodeSSBOIn", 0);
    RegisterSingleSSBO("FlatBVHNodeSSBOIn", 0);
    RegisterSingleSSBO("BucketBaseSSBOIn", sizeof(uint32_t) * 16);
    RegisterSingleSSBO("TriangleMeshSSBOIn", 0);
    RegisterSSBOs("RayGeneratorSSBOIn", RawRendererRef()->dimensions.x * RawRendererRef()->dimensions.y * sizeof(RayGenerator));
    RegisterReadSSBOs("OverlaySSBO", sizeof(OverlaySSBO));
    RegisterImageSampler3D("densityImage", 2, 2, 2);

    // TODO: edit and put in ResizeRenderer
    RegisterSingleSSBO("QueueSSBO", QUEUE_HEADER_BYTES + sizeof(uint32_t) * QUEUE_SLOTS * ((uint32_t)RawRendererRef()->dimensions.x * (uint32_t)RawRendererRef()->dimensions.y));
    RegisterIndirectSSBO("IndirectArgsSSBO", QUEUE_SLOTS * 16);

    // register shaders
    RegisterNativeShader("vertex");
    RegisterNativeShader("centroids");
    RegisterNativeShader("histogram");
    RegisterNativeShader("history");
    RegisterNativeShader("scatter");
    RegisterNativeShader("leaves");
    RegisterNativeShader("bvh");
    RegisterNativeShader("rebind");
    RegisterNativeShader("default");
    RegisterNativeShader("path");
    RegisterNativeShader("fluid");
    RegisterNativeShader("denoise");
    RegisterNativeShader("tonemap");
    RegisterNativeShader("analyze");
    RegisterNativeShader("overlay");
    RegisterNativeShader("args");
    RegisterNativeShader("test_push"); // TODO: delete
    RegisterNativeShader("test_paint"); // TODO: delete

    // bind resources
    #define BIND2ARR(name, cpuname, stride) FindAndBindUpdateSingleSSBO(name, \
        (void*)(&(RawRendererRef()->geometry.cpuname.data)), \
        (SchrodingBool){FALSE, (SchrodingBoolValue){.raw = &(RawRendererRef()->geometry.changes.update_##cpuname)}}, \
        (SchrodingRef){TRUE, &(RawRendererRef()->geometry.cpuname.size)}, \
        (SchrodingRef){TRUE, &(RawRendererRef()->geometry.cpuname.maxsize)}, \
        sizeof(stride));
    #define BINDRESIZE2ARR(name, cpuname, stride) FindAndBindResizeSingleSSBO(name, \
        (SchrodingBool){FALSE, (SchrodingBoolValue){.raw = &(RawRendererRef()->geometry.changes.update_##cpuname)}}, \
        (SchrodingRef){TRUE, &(RawRendererRef()->geometry.cpuname.maxsize)}, \
        sizeof(stride));
    #define BINDBVHRESIZE(name, sizename, stride) FindAndBindResizeSingleSSBO(name, \
        (SchrodingBool){TRUE, (SchrodingBoolValue){.evaluator = CheckAndResolveBVHUpdate }}, \
        (SchrodingRef){TRUE, &(RawRendererRef()->geometry.changes.bvh_##sizename)}, \
        stride);
    BIND2ARR("TransformsSSBOIn", meshes, MeshDescriptor);
    BIND2ARR("NormalSSBOIn", normals, vec4);
    BIND2ARR("UVSSBOIn", uvs, vec2);
    BIND2ARR("MaterialSSBOIn", materials, SurfaceMaterial);
    BIND2ARR("LightSSBOIn", lights, SceneLight);
    BIND2ARR("SkinSSBOIn", skins, VertexSkin);
    BIND2ARR("PoseSSBOIn", poses, mat4);
    BIND2ARR("TriangleSSBOIn", triangles, Triangle);
    BIND2ARR("VertexSSBOIn", vertices, vec4);
    BIND2ARR("SplatSourceSSBOIn", splats, GaussianSplat);
    BIND2ARR("EmissiveSSBOIn", emissives, TriangleID);
    BINDRESIZE2ARR("TransformedVertexSSBOIn", vertices, vec4);
    BINDRESIZE2ARR("TransformedNormalSSBOIn", normals, vec4);
    BINDRESIZE2ARR("SplatSSBOIn", splats, GaussianSplat);
    FindAndBindResizeSingleSSBO("SubsurfacePosedSSBOIn",
        (SchrodingBool){FALSE, (SchrodingBoolValue){.raw = SubsurfacePosedResize()}},
        (SchrodingRef){TRUE, SubsurfacePosedWords()},
        sizeof(uint32_t));
    BINDBVHRESIZE("WorkGroupHistorySSBOIn", groups, 16 * sizeof(uint32_t));
    BINDBVHRESIZE("WorkGroupOffsetSSBOIn", groups, 16 * sizeof(uint32_t));
    BINDBVHRESIZE("MortonSSBOIn", maxcount, sizeof(uint32_t));
    BINDBVHRESIZE("IndexSSBOIn", maxcount, sizeof(uint32_t));
    BINDBVHRESIZE("MortonSwapSSBOIn", maxcount, sizeof(uint32_t));
    BINDBVHRESIZE("IndexSwapSSBOIn", maxcount, sizeof(uint32_t));
    BINDBVHRESIZE("BoundingBoxSSBOIn", maxcount, sizeof(AxisAlignedBoundingBox));
    BINDBVHRESIZE("BVHNodeSSBOIn", fullcount, sizeof(BVHNode) * 2);
    BINDBVHRESIZE("FlatBVHNodeSSBOIn", fullcount, sizeof(FlatBVHNode) * 2);
    BINDBVHRESIZE("TriangleMeshSSBOIn", maxcount, sizeof(uint32_t));
    FindAndBindUpdateSingleSSBO("EmissionAliasSSBOIn",
        (void*)(&(RawRendererRef()->geometry.aliases.data)),
        (SchrodingBool){FALSE, (SchrodingBoolValue){.raw = &(RawRendererRef()->geometry.changes.update_emissives)}},
        (SchrodingRef){TRUE, &(RawRendererRef()->geometry.aliases.size)},
        (SchrodingRef){TRUE, &(RawRendererRef()->geometry.aliases.maxsize)},
        sizeof(EmissionAlias));
    FindAndBindUpdateSingleSSBO("TextureSSBOIn",
        (void*)(&(RawRendererRef()->geometry.textures.data)),
        (SchrodingBool){TRUE, (SchrodingBoolValue){.evaluator = CheckAndResolveTextureUpdate }},
        (SchrodingRef){TRUE, &(RawRendererRef()->geometry.textures.size)},
        (SchrodingRef){TRUE, &(RawRendererRef()->geometry.textures.size)},
        sizeof(uint32_t));
    FindAndBindUpdateSingleSSBO("SubsurfaceSSBOIn",
        (void*)(&(RawRendererRef()->geometry.gsss.data)),
        (SchrodingBool){TRUE, (SchrodingBoolValue){.evaluator = CheckAndResolveSubsurfaceUpdate }},
        (SchrodingRef){TRUE, &(RawRendererRef()->geometry.gsss.size)},
        (SchrodingRef){TRUE, &(RawRendererRef()->geometry.gsss.size)},
        sizeof(uint32_t));
    FindAndBindWriteSampler3D("densityImage",
        (void*)(&(RawRendererRef()->geometry.fluid.density)),
        (SchrodingBool){FALSE, (SchrodingBoolValue){.raw = &(RawRendererRef()->geometry.changes.update_simulation)}},
        (SchrodingRef){TRUE, &(RawRendererRef()->geometry.fluid.width)},
        (SchrodingRef){TRUE, &(RawRendererRef()->geometry.fluid.length)},
        (SchrodingRef){TRUE, &(RawRendererRef()->geometry.fluid.height)});
    #undef BIND2ARR
    #undef BINDRESIZE2ARR
    #undef BINDBVHRESIZE
    return TRUE;
}

static BOOL CreateVulkanQueue(VkQueue* queue) {
	VulkanFamilyGroup families = VUTIL_FindQueueFamilies(RawRendererRef()->vulkan.core.general.gpu);
    vkGetDeviceQueue(
		RawRendererRef()->vulkan.core.general.interface,
		families.graphics.value,
		0,
		queue);
    return TRUE;
}

static BOOL CreateVulkanCommands(VulkanCommands* commands) {
	// create command pool
    VulkanFamilyGroup queueFamilyIndices = VUTIL_FindQueueFamilies(RawRendererRef()->vulkan.core.general.gpu);
    VkCommandPoolCreateInfo poolInfo = { 0 };
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = queueFamilyIndices.graphics.value;
    VkResult result = vkCreateCommandPool(
		RawRendererRef()->vulkan.core.general.interface,
		&poolInfo, NULL, &(commands->pool));
    if (result != VK_SUCCESS) {
		EZ_FATAL("Failed to create command pool!");
		return FALSE;
	}

	// create command buffers
	VkCommandBufferAllocateInfo allocInfo = { 0 };
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = commands->pool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = CPUSWAP_LENGTH;
    result = vkAllocateCommandBuffers(
		RawRendererRef()->vulkan.core.general.interface,
		&allocInfo,
		commands->commands);
    if (result != VK_SUCCESS) {
		EZ_FATAL("Failed to create command buffer");
		return FALSE;
	}

    return TRUE;
}

static BOOL CreateVulkanSyncro(VulkanSyncro* syncro) {
	for (int i = 0; i < CPUSWAP_LENGTH; i++) {
        VkFenceCreateInfo fenceInfo = { 0 };
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (i != 0) fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VkResult result = vkCreateFence(
			RawRendererRef()->vulkan.core.general.interface,
			&fenceInfo, NULL, &(syncro->fences[i]));
        if (result != VK_SUCCESS) {
			EZ_FATAL("Failed to create fence");
			return FALSE;
		}
    }
	return TRUE;
}

static BOOL CreateVulkanScheduler(VulkanScheduler* scheduler) {
	// create syncro
	if (!CreateVulkanSyncro(&(scheduler->syncro))) return FALSE;

	// create commands
	if (!CreateVulkanCommands(&(scheduler->commands))) return FALSE;

	// create queue
	if (!CreateVulkanQueue(&(scheduler->queue))) return FALSE;

    // create semaphore
    VkSemaphoreTypeCreateInfo typeInfo = { 0 };
    typeInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    typeInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    typeInfo.initialValue = 0;
    VkSemaphoreCreateInfo sci = { 0 };
    sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    sci.pNext = &typeInfo;
    vkCreateSemaphore(RawRendererRef()->vulkan.core.general.interface, &sci, NULL, &scheduler->semaphore);
    scheduler->signal = 0;

    return TRUE;
}

static BOOL CreateVulkanTransfer(VulkanTransfer* transfer) {
    VulkanFamilyGroup families = VUTIL_FindQueueFamilies(RawRendererRef()->vulkan.core.general.gpu);
    vkGetDeviceQueue(RawRendererRef()->vulkan.core.general.interface, families.transfer.value, 0, &transfer->queue);
    VkCommandPoolCreateInfo pi = { 0 };
    pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pi.queueFamilyIndex = families.transfer.value;
    vkCreateCommandPool(RawRendererRef()->vulkan.core.general.interface, &pi, NULL, &transfer->pool);
    VkCommandBufferAllocateInfo ai = { 0 };
    ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    ai.commandPool = transfer->pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = CPUSWAP_LENGTH;
    vkAllocateCommandBuffers(RawRendererRef()->vulkan.core.general.interface, &ai, transfer->commands);
    VkSemaphoreTypeCreateInfo sti = { 0 };
    sti.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    sti.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    sti.initialValue = 0;
    VkSemaphoreCreateInfo sci = { 0 };
    sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    sci.pNext = &sti;
    vkCreateSemaphore(RawRendererRef()->vulkan.core.general.interface, &sci, NULL, &transfer->semaphore);
    transfer->signal = 0;
    transfer->pending = 0;
    transfer->index = 0;
    transfer->offset = 0;
    VUTIL_CreateBuffer(
        INITIAL_TRANSFER_STAGE_SIZE,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &transfer->staging);
    vkMapMemory(RawRendererRef()->vulkan.core.general.interface,
        transfer->staging.memory, 0, INITIAL_TRANSFER_STAGE_SIZE, 0,
        &transfer->mapped);
    transfer->size = INITIAL_TRANSFER_STAGE_SIZE;
    return TRUE;
}

static BOOL CreateVulkanGeneral(VulkanGeneral* general) {
	// error check for validation layer support
    if (ENABLE_VK_VALIDATION_LAYERS && !VUTIL_CheckValidationLayerSupport()) {
		logwarn("Requested validation layers are not available");
        SUPER_DISABLE_VALIDATION_LAYERS();
	}

    // create app info (technically optional)
    VkApplicationInfo appInfo = { 0 };
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "Prism Renderer";
    appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.pEngineName = "Prism Engine";
    appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.apiVersion = VK_API_VERSION_1_2;

    // create info
    VkInstanceCreateInfo createInfo = { 0 };
    createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pApplicationInfo = &appInfo;
    createInfo.enabledExtensionCount = (uint32_t)(RawRendererRef()->vulkan.metadata.extensions.required.size);
    createInfo.ppEnabledExtensionNames = RawRendererRef()->vulkan.metadata.extensions.required.data;
    VkDebugUtilsMessengerCreateInfoEXT debugCreateInfo = { 0 };
    if (ENABLE_VK_VALIDATION_LAYERS) {
        createInfo.enabledLayerCount = RawRendererRef()->vulkan.metadata.validation.size;
        createInfo.ppEnabledLayerNames = RawRendererRef()->vulkan.metadata.validation.data;

        // set up additional debug callback for the creation of the instance
        debugCreateInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        debugCreateInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debugCreateInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        debugCreateInfo.pfnUserCallback = VUTIL_VulkanDebugCallback;
        createInfo.pNext = (VkDebugUtilsMessengerCreateInfoEXT*)&debugCreateInfo;
    } else {
        createInfo.enabledLayerCount = 0;
    }

    // create instance
    VkResult result = vkCreateInstance(&createInfo, NULL, &(general->instance));
    if (result != VK_SUCCESS) {
		EZ_FATAL("Failed to create vulkan instance");
		return FALSE;
	}

	// create validation messenger
    if (ENABLE_VK_VALIDATION_LAYERS) {
		VkDebugUtilsMessengerCreateInfoEXT createInfo = { 0 };
		createInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
		createInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
		createInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
		createInfo.pfnUserCallback = VUTIL_VulkanDebugCallback;
		createInfo.pUserData = NULL;
		PFN_vkCreateDebugUtilsMessengerEXT messenger_extension = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(general->instance, "vkCreateDebugUtilsMessengerEXT");
		if (messenger_extension == NULL) {
			EZ_FATAL("Failed to set up debug messenger");
			return FALSE;
		}
		messenger_extension(general->instance, &createInfo, NULL, &(general->messenger));
	}

	// pick gpu
	uint32_t deviceCount = 0;
    vkEnumeratePhysicalDevices(general->instance, &deviceCount, NULL);
    if (deviceCount == 0) {
		EZ_FATAL("No devices with vulkan support were found");
		return FALSE;
	}
    VkPhysicalDevice* devices = EZ_ALLOC(deviceCount, sizeof(VkPhysicalDevice));
    vkEnumeratePhysicalDevices(general->instance, &deviceCount, devices);
    uint32_t score = 0;
    uint32_t ind = 0;
    for (uint32_t i = 0; i < deviceCount; i++) {
        // check if device is suitable
        VulkanFamilyGroup families = VUTIL_FindQueueFamilies(devices[i]);
        if (!families.graphics.exists) continue;
        if (!VUTIL_CheckGPUExtensionSupport(devices[i])) continue;

        uint32_t curr_score = 0;
        VkPhysicalDeviceProperties deviceProperties;
        VkPhysicalDeviceFeatures deviceFeatures;
        vkGetPhysicalDeviceProperties(devices[i], &deviceProperties);
        vkGetPhysicalDeviceFeatures(devices[i], &deviceFeatures);
        if (deviceProperties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) curr_score += 10000;
        curr_score += deviceProperties.limits.maxImageDimension2D;
        if (!deviceFeatures.geometryShader) curr_score = 0;
        if (!deviceFeatures.samplerAnisotropy) curr_score = 0;
        if (curr_score > score) {
            score = curr_score;
            ind = i;
        }
    }
    if (score == 0) {
		EZ_FATAL("A suitable GPU could not be found");
		return FALSE;
	}
    VkPhysicalDeviceProperties dp;
    vkGetPhysicalDeviceProperties(devices[ind], &dp);
	strcpy(general->gpuname, dp.deviceName);
    general->gpu = devices[ind];
    EZ_FREE(devices);

	// create device interface
	VulkanFamilyGroup families = VUTIL_FindQueueFamilies(general->gpu);
    VkDeviceQueueCreateInfo queueInfos[2];
    float priority = 1.0f;
    uint32_t queueCount = 1;
    queueInfos[0] = (VkDeviceQueueCreateInfo){ 0 };
    queueInfos[0].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfos[0].queueFamilyIndex = families.graphics.value;
    queueInfos[0].queueCount = 1;
    queueInfos[0].pQueuePriorities = &priority;
    if (families.transfer.value != families.graphics.value) {
        queueInfos[1] = (VkDeviceQueueCreateInfo){ 0 };
        queueInfos[1].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queueInfos[1].queueFamilyIndex = families.transfer.value;
        queueInfos[1].queueCount = 1;
        queueInfos[1].pQueuePriorities = &priority;
        queueCount = 2;
    }
    VkPhysicalDeviceFeatures deviceFeatures = { 0 };
    deviceFeatures.samplerAnisotropy = VK_TRUE;
    deviceFeatures.sampleRateShading = VK_TRUE;
    VkPhysicalDeviceTimelineSemaphoreFeatures timelineFeatures = { 0 };
    timelineFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES;
    timelineFeatures.timelineSemaphore = VK_TRUE;
    timelineFeatures.pNext = FrameCapturePrepareDevice(general->gpu, families.graphics.value, &deviceFeatures, &(RawRendererRef()->vulkan.metadata.extensions.device));
    VkDeviceCreateInfo deviceCreateInfo = { 0 };
    deviceCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    deviceCreateInfo.pNext = &timelineFeatures;
    deviceCreateInfo.pQueueCreateInfos = queueInfos;
    deviceCreateInfo.queueCreateInfoCount = queueCount;
    deviceCreateInfo.pEnabledFeatures = &deviceFeatures;
    deviceCreateInfo.enabledExtensionCount = RawRendererRef()->vulkan.metadata.extensions.device.size;
    deviceCreateInfo.ppEnabledExtensionNames = RawRendererRef()->vulkan.metadata.extensions.device.data;
    result = vkCreateDevice(general->gpu, &deviceCreateInfo, NULL, &(general->interface));
	if (result != VK_SUCCESS) {
		EZ_FATAL("Failed to create logical device");
		return FALSE;
	}

    return TRUE;
}

static BOOL CreateVulkanMetadata(VulkanMetadata* metadata) {
	// set up validation layers
    ARRLIST_StaticString_add(&(metadata->validation), "VK_LAYER_KHRONOS_validation");

    // set up required extensions
    if (ENABLE_VK_VALIDATION_LAYERS) {
        ARRLIST_StaticString_add(&(metadata->extensions.required), VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    }

    return TRUE;
}

static BOOL CreateVulkanCore(VulkanCore* core) {
	if (!CreateVulkanGeneral(&(core->general))) return FALSE;
    FrameCaptureInitialize(); // must happen before pipelines are init!
    if (!CreateVulkanTransfer(&(core->transfer))) return FALSE;
	if (!CreateVulkanScheduler(&(core->scheduler))) return FALSE;
    if (!CreateVulkanResources()) return FALSE;
    return TRUE;
}

BOOL InitializeVulkan(VulkanObject* vulkan) {
	if (!CreateVulkanMetadata(&(vulkan->metadata))) return FALSE;
	if (!CreateVulkanCore(&(vulkan->core))) return FALSE;
    return TRUE;
}

void DestroyVulkan(VulkanObject* vulkan) {
    vkDeviceWaitIdle(vulkan->core.general.interface);
    ARRLIST_StaticString_clear(&(vulkan->metadata.validation));
    ARRLIST_StaticString_clear(&(vulkan->metadata.extensions.required));
    ARRLIST_StaticString_clear(&(vulkan->metadata.extensions.device));
    UnregisterShaders();
    DestroyVulkanResources();
    vkFreeCommandBuffers(vulkan->core.general.interface, vulkan->core.transfer.pool, CPUSWAP_LENGTH, vulkan->core.transfer.commands);
    vkDestroyCommandPool(vulkan->core.general.interface, vulkan->core.transfer.pool, NULL);
    vkDestroySemaphore(vulkan->core.general.interface, vulkan->core.transfer.semaphore, NULL);
    vkUnmapMemory(vulkan->core.general.interface, vulkan->core.transfer.staging.memory);
    VUTIL_DestroyBuffer(vulkan->core.transfer.staging);
    for (int i = 0; i < CPUSWAP_LENGTH; i++)
        vkDestroyFence(vulkan->core.general.interface, vulkan->core.scheduler.syncro.fences[i], NULL);
    vkDestroyCommandPool(vulkan->core.general.interface, vulkan->core.scheduler.commands.pool, NULL);
    vkDestroySemaphore(vulkan->core.general.interface, vulkan->core.scheduler.semaphore, NULL);
    if (ENABLE_VK_VALIDATION_LAYERS) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy_messenger = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(vulkan->core.general.instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy_messenger != NULL)
            destroy_messenger(vulkan->core.general.instance, vulkan->core.general.messenger, NULL);
    }
    vkDestroyDevice(vulkan->core.general.interface, NULL);
    vkDestroyInstance(vulkan->core.general.instance, NULL);
}
