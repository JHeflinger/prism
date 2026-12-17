#include "vresource.h"
#include "renderer/vulkan/vshaders.h"
#include "renderer/vulkan/vutils.h"
#include "renderer/renderer.h"
#include <util/logger.h>
#include <easyobjects.h>
#include <easyhash.h>

DECLARE_ARRLIST(VkBufferMemoryBarrier);
IMPL_ARRLIST(VkBufferMemoryBarrier);
typedef struct {
    BOOL reading;
    BOOL open;
    BOOL resizing;
    BOOL transferring;
    size_t readslot;
    ARRLIST_VkBufferMemoryBarrier barriers;
} ResourceSyncer;

typedef enum {
    UPDATE_BIND,
    RESIZE_BIND,
} ResourceBindType;

typedef struct {
    void** src;
    SchrodingBool evaluator;
    SchrodingRef size;
    SchrodingRef w;
    SchrodingRef l;
    SchrodingRef h;
    SchrodingRef maxsize;
    size_t stride;
    ResourceBindType type;
} ResourceBinding;

typedef struct {
    VulkanResourceType type;
    VulkanDataBuffer buffers[CPUSWAP_LENGTH];
    VulkanDataBuffer bridges[CPUSWAP_LENGTH];
    VulkanResourceMapping mapped[CPUSWAP_LENGTH];
    VulkanImage images[CPUSWAP_LENGTH];
    VulkanImageSampler sampler;
    VulkanDataBuffer single;
    size_t size;
    size_t w;
    size_t l;
    size_t h;
    VulkanImageFormat format;
    BOOL readable;
    BOOL writeable;
    BOOL multiple;
    BOOL bound;
    ResourceBinding binding;
    VkBufferUsageFlags usage_plus;
} AbstractedResource;
DECLARE_ARRLIST(AbstractedResource);
IMPL_ARRLIST(AbstractedResource);

static HASHMAP_ResourceMap g_resource_mapping = { 0 };
static ARRLIST_AbstractedResource g_resources = { 0 };
static ResourceSyncer g_syncer = { 0 };
static ARRLIST_VulkanResourceHandle g_readables = { 0 };
static ARRLIST_VulkanResourceHandle g_bound = { 0 };

static size_t BytesPerPixel(VulkanImageFormat format) {
    switch (format) {
        case RGBASF32IMAGE: return 4 * sizeof(float);
        case RGBASF16IMAGE: return 4 * sizeof(uint16_t);
        case RGBAUN8IMAGE:  return 4 * sizeof(uint8_t);
        default: EZ_FATAL("No pixel size known for image format %d", (int)format);
    }
    return 0;
}

static BOOL BindingTriggered(ResourceBinding* binding) {
    if (binding->evaluator.evaluate) return binding->evaluator.value.evaluator(FALSE);
    return binding->evaluator.value.raw && *(binding->evaluator.value.raw);
}

VulkanResourceHandle RegisterUniformBuffer(const char* name, size_t size) {
    EZ_ASSERT(size != 0, "Cannot register \"%s\" - no zero-size uniform buffers allowed", name);
    if (ResourceExists(name)) {
        logerror("Unable to register uniform buffer \"%s\" - a resource has already been registered under that name!", name);
        return FindResource(name);
    }
    AbstractedResource ar = { 0 };
    ar.type = UNIFORM_BUFFER;
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        VUTIL_CreateBuffer(
            size, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &(ar.buffers[i]));
        vkMapMemory(
            RawRendererRef()->vulkan.core.general.interface,
            ar.buffers[i].memory,
            0, size, 0, &(ar.mapped[i]));
    }
    ar.size = size;
    ar.multiple = TRUE;
    ARRLIST_AbstractedResource_add(&g_resources, ar);
    HASHMAP_ResourceMap_set(&g_resource_mapping, MakeResourceName(name), g_resources.size - 1);
    return g_resources.size - 1;
}

VulkanResourceHandle RegisterImageSampler3D(const char* name, size_t w, size_t l, size_t h) {
    AbstractedResource ar = { 0 };
    ar.size = w * l * h;
    EZ_ASSERT(ar.size != 0, "Cannot register \"%s\" - no zero-size image samplers allowed", name);
    if (ResourceExists(name)) {
        logerror("Unable to register 3D image sampler \"%s\" - a resource has already been registered under that name!", name);
        return FindResource(name);
    }
    ar.type = IMAGE_SAMPLER;
    ar.w = w;
    ar.l = l;
    ar.h = h;
    VUTIL_CreateImage3D(
        w, l, h, 1,
        VK_SAMPLE_COUNT_1_BIT,
        VK_FORMAT_R32_SFLOAT,
        VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT,
        &(ar.sampler.image));
    ar.sampler.sampler = VUTIL_CreateSampler3D();
    ARRLIST_AbstractedResource_add(&g_resources, ar);
    HASHMAP_ResourceMap_set(&g_resource_mapping, MakeResourceName(name), g_resources.size - 1);
    return g_resources.size - 1;
}

VulkanResourceHandle RegisterStorageImage(const char* name, size_t w, size_t h, VulkanImageFormat format) {
    size_t size = w * h;
    EZ_ASSERT(size != 0, "Cannot register \"%s\" - no zero-size images allowed", name);
    if (ResourceExists(name)) {
        logerror("Unable to register storage image \"%s\" - a resource has already been registered under that name!", name);
        return FindResource(name);
    }
    AbstractedResource ar = { 0 };
    ar.type = STORAGE_IMAGE;
    ar.format = format;
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        VUTIL_CreateImage(
            w, h, 1,
            VK_SAMPLE_COUNT_1_BIT,
            (VkFormat)format,
            VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_STORAGE_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT,
            &(ar.images[i]));
        VUTIL_TransitionImageLayout(
            ar.images[i].image,
            (VkFormat)format,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_GENERAL,
            1);
    }
    ar.size = size;
    ar.w = w;
    ar.h = h;
    ar.l = 1;
    ar.readable = FALSE;
    ar.multiple = TRUE;
    ARRLIST_AbstractedResource_add(&g_resources, ar);
    HASHMAP_ResourceMap_set(&g_resource_mapping, MakeResourceName(name), g_resources.size - 1);
    return g_resources.size - 1;
}

VulkanResourceHandle RegisterReadingImage(const char* name, size_t w, size_t h, VulkanImageFormat format) {
    size_t size = w * h;
    EZ_ASSERT(size != 0, "Cannot register \"%s\" - no zero-size images allowed", name);
    if (ResourceExists(name)) {
        logerror("Unable to register reading image \"%s\" - a resource has already been registered under that name!", name);
        return FindResource(name);
    }
    AbstractedResource ar = { 0 };
    ar.type = STORAGE_IMAGE;
    ar.format = format;
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        VUTIL_CreateImage(
            w, h, 1,
            VK_SAMPLE_COUNT_1_BIT,
            (VkFormat)format,
            VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT,
            &(ar.images[i]));
        VUTIL_TransitionImageLayout(
            ar.images[i].image,
            (VkFormat)format,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_GENERAL,
            1);
        VUTIL_CreateBuffer(
            size * BytesPerPixel(format),
            VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
            &(ar.bridges[i]));
        vkMapMemory(RawRendererRef()->vulkan.core.general.interface, ar.bridges[i].memory, 0, VK_WHOLE_SIZE, 0, &(ar.mapped[i]));
    }
    ar.size = size;
    ar.w = w;
    ar.h = h;
    ar.l = 1;
    ar.readable = TRUE;
    ar.multiple = TRUE;
    ARRLIST_AbstractedResource_add(&g_resources, ar);
    HASHMAP_ResourceMap_set(&g_resource_mapping, MakeResourceName(name), g_resources.size - 1);
    ARRLIST_VulkanResourceHandle_add(&g_readables, g_resources.size - 1);
    return g_resources.size - 1;
}

VulkanResourceHandle RegisterWriteSingleSSBO(const char* name, size_t size) {
    if (ResourceExists(name)) {
        logerror("Unable to register storage image \"%s\" - a resource has already been registered under that name!", name);
        return FindResource(name);
    }
    if (size == 0) size = 1;
    AbstractedResource ar = { 0 };
    ar.type = STORAGE_BUFFER;
    ar.size = size;
    ar.writeable = TRUE;
    ar.readable = FALSE;
    ar.multiple = FALSE;
    VUTIL_CreateStorageBuffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &(ar.single));
    ARRLIST_AbstractedResource_add(&g_resources, ar);
    HASHMAP_ResourceMap_set(&g_resource_mapping, MakeResourceName(name), g_resources.size - 1);
    return g_resources.size - 1;
}

VulkanResourceHandle RegisterSingleSSBO(const char* name, size_t size) {
    if (ResourceExists(name)) {
        logerror("Unable to register storage image \"%s\" - a resource has already been registered under that name!", name);
        return FindResource(name);
    }
    if (size == 0) size = 1;
    AbstractedResource ar = { 0 };
    ar.type = STORAGE_BUFFER;
    ar.size = size;
    ar.writeable = FALSE;
    ar.readable = FALSE;
    ar.multiple = FALSE;
    VUTIL_CreateStorageBuffer(size, 0, &(ar.single));
    ARRLIST_AbstractedResource_add(&g_resources, ar);
    HASHMAP_ResourceMap_set(&g_resource_mapping, MakeResourceName(name), g_resources.size - 1);
    return g_resources.size - 1;
}

VulkanResourceHandle RegisterIndirectSSBO(const char* name, size_t size) {
    if (ResourceExists(name)) {
        logerror("Unable to register storage image \"%s\" - a resource has already been registered under that name!", name);
        return FindResource(name);
    }
    if (size == 0) size = 1;
    AbstractedResource ar = { 0 };
    ar.type = STORAGE_BUFFER;
    ar.size = size;
    ar.writeable = FALSE;
    ar.readable = FALSE;
    ar.multiple = FALSE;
    ar.usage_plus = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    VUTIL_CreateStorageBuffer(size, ar.usage_plus, &(ar.single));
    ARRLIST_AbstractedResource_add(&g_resources, ar);
    HASHMAP_ResourceMap_set(&g_resource_mapping, MakeResourceName(name), g_resources.size - 1);
    return g_resources.size - 1;
}

VulkanResourceHandle RegisterSSBOs(const char* name, size_t size) {
    if (ResourceExists(name)) {
        logerror("Unable to register storage image \"%s\" - a resource has already been registered under that name!", name);
        return FindResource(name);
    }
    if (size == 0) size = 1;
    AbstractedResource ar = { 0 };
    ar.type = STORAGE_BUFFER;
    ar.size = size;
    ar.writeable = FALSE;
    ar.readable = FALSE;
    ar.multiple = TRUE;
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        VUTIL_CreateStorageBuffer(size, 0, &(ar.buffers[i]));
    }
    ARRLIST_AbstractedResource_add(&g_resources, ar);
    HASHMAP_ResourceMap_set(&g_resource_mapping, MakeResourceName(name), g_resources.size - 1);
    return g_resources.size - 1;
}

VulkanResourceHandle RegisterReadSSBOs(const char* name, size_t size) {
    if (ResourceExists(name)) {
        logerror("Unable to register storage image \"%s\" - a resource has already been registered under that name!", name);
        return FindResource(name);
    }
    if (size == 0) size = 1;
    AbstractedResource ar = { 0 };
    ar.type = STORAGE_BUFFER;
    ar.size = size;
    ar.writeable = FALSE;
    ar.readable = TRUE;
    ar.multiple = TRUE;
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        VUTIL_CreateBuffer(
		    size,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
		    &(ar.buffers[i]));
        VUTIL_CreateBuffer(
            size,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
            &(ar.bridges[i]));
        vkMapMemory(RawRendererRef()->vulkan.core.general.interface, ar.bridges[i].memory, 0, VK_WHOLE_SIZE, 0, &(ar.mapped[i]));
    }
    ARRLIST_AbstractedResource_add(&g_resources, ar);
    HASHMAP_ResourceMap_set(&g_resource_mapping, MakeResourceName(name), g_resources.size - 1);
    ARRLIST_VulkanResourceHandle_add(&g_readables, g_resources.size - 1);
    return g_resources.size - 1;
}

BOOL ResourceExists(const char* name) {
    return HASHMAP_ResourceMap_has(&g_resource_mapping, MakeResourceName(name));
}

VulkanResourceHandle FindResource(const char* name) {
    if (ResourceExists(name)) {
        return HASHMAP_ResourceMap_get(&g_resource_mapping, MakeResourceName(name));
    }
    logerror("Unable to find resource \"%s\" - are you sure it has been registered?", name);
    return INVALID_RESOURCE;
}

VulkanResourceMapping* FindResourceMappings(const char* name) {
    if (!ResourceExists(name)) {
        logerror("Unable to find mapping for resource \"%s\" - are you sure it has been registered?", name);
        return NULL;
    }
    return ResourceMappings(FindResource(name));
}

VulkanResourceMapping* ResourceMappings(VulkanResourceHandle handle) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(g_resources.data[handle].type == UNIFORM_BUFFER, "Only uniform buffers have mappings available, \"%u\" is not a uniform buffer!", handle);
    return g_resources.data[handle].mapped;
}

VulkanDataBuffer* FindResourceBuffers(const char* name) {
    if (!ResourceExists(name)) {
        logerror("Unable to find buffers for resource \"%s\" - are you sure it has been registered?", name);
        return NULL;
    }
    return ResourceBuffers(FindResource(name));
}

VulkanDataBuffer* ResourceBuffers(VulkanResourceHandle handle) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    switch (g_resources.data[handle].type) {
        case UNIFORM_BUFFER:
            return g_resources.data[handle].buffers;
        case STORAGE_BUFFER:
            if (!g_resources.data[handle].multiple) return &(g_resources.data[handle].single);
            else return g_resources.data[handle].buffers;
        default: break;
    }
    EZ_ASSERT(FALSE, "Resource \"%d\" does not feature resource buffers", handle);
}

VulkanImage* FindResourceImages(const char* name) {
    if (!ResourceExists(name)) {
        logerror("Unable to find images for resource \"%s\" - are you sure it has been registered?", name);
        return NULL;
    }
    return ResourceImages(FindResource(name));
}

VulkanImage* ResourceImages(VulkanResourceHandle handle) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(g_resources.data[handle].type == STORAGE_IMAGE, "Only storage images have images available, \"%u\" is not a storage image!", handle);
    return g_resources.data[handle].images;
}

VulkanImageSampler* FindResourceImageSampler(const char* name) {
    if (!ResourceExists(name)) {
        logerror("Unable to find image sampler for resource \"%s\" - are you sure it has been registered?", name);
        return NULL;
    }
    return ResourceImageSampler(FindResource(name));
}

VulkanImageSampler* ResourceImageSampler(VulkanResourceHandle handle) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(g_resources.data[handle].type == IMAGE_SAMPLER, "Only image samplers have samplers available, \"%u\" is not an image sampler!", handle);
    return &(g_resources.data[handle].sampler);
}

BOOL FindAndWriteUniformBuffer(const char* name, void* src, size_t frame) {
    if (!ResourceExists(name)) {
        logerror("Unable to find buffers for resource \"%s\" - are you sure it has been registered?", name);
        return FALSE;
    }
    WriteUniformBuffer(FindResource(name), src, frame);
    return TRUE;
}

void WriteUniformBuffer(VulkanResourceHandle handle, void* src, size_t frame) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(frame < CPUSWAP_LENGTH, "Invalid frame: %d, cannot write to a frame past the existing ones in flight: %d", (int)frame, CPUSWAP_LENGTH);
    EZ_ASSERT(g_resources.data[handle].type == UNIFORM_BUFFER, "Cannot write to resource \"%u\", it is not a uniform buffer!", handle);
    memcpy(ResourceMappings(handle)[frame], src, g_resources.data[handle].size);
}

BOOL FindAndWriteImageSampler3D(const char* name, void* src, size_t w, size_t l, size_t h) {
    if (!ResourceExists(name)) {
        logerror("Unable to find sampler for resource \"%s\" - are you sure it has been registered?", name);
        return FALSE;
    }
    WriteImageSampler3D(FindResource(name), src, w, l, h);
    return TRUE;
}

void WriteImageSampler3D(VulkanResourceHandle handle, void* src, size_t w, size_t l, size_t h) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(g_resources.data[handle].type == IMAGE_SAMPLER, "Cannot write to resource \"%u\", it is not an image sampler!", handle);
    EZ_ASSERT(w*l*h != 0, "Cannot write to sample %d, image sampler cannot be of size zero!", (int)handle);
    AbstractedResource* ar = &(g_resources.data[handle]);
    if (ar->w != w || ar->l != l || ar->h != h) {
        if (g_syncer.open && !g_syncer.resizing) {
            g_syncer.resizing = TRUE;
            if (g_syncer.transferring) VUTIL_EndTransferCommands();
            g_syncer.transferring = TRUE;
            VUTIL_BeginTransferCommands();
            vkDeviceWaitIdle(RawRendererRef()->vulkan.core.general.interface);
        }
        VUTIL_DestroyImage(ar->sampler.image);
        vkDestroySampler(RawRendererRef()->vulkan.core.general.interface, ar->sampler.sampler, NULL);
        ar->w = w;
        ar->l = l;
        ar->h = h;
        VUTIL_CreateImage3D(
        w, l, h, 1,
        VK_SAMPLE_COUNT_1_BIT,
        VK_FORMAT_R32_SFLOAT,
        VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT,
        &(ar->sampler.image));
        ar->sampler.sampler = VUTIL_CreateSampler3D();
    }
    VUTIL_UploadImage3D(&(ar->sampler.image), src, w, h, l, VK_FORMAT_R32_SFLOAT);
}

BOOL FindAndResizeImage(const char* name, size_t w, size_t h) {
    if (!ResourceExists(name)) {
        logerror("Unable to find storage image for resource \"%s\" - are you sure it has been registered?", name);
        return FALSE;
    }
    ResizeImage(FindResource(name), w, h);
    return TRUE;
}

void ResizeImage(VulkanResourceHandle handle, size_t w, size_t h) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(g_resources.data[handle].type == STORAGE_IMAGE, "Cannot resize resource \"%u\", it is not a storage image!", handle);
    EZ_ASSERT(w*h != 0, "Cannot resize %d, image cannot be of size zero!", (int)handle);
    AbstractedResource* ar = &(g_resources.data[handle]);
    if (w == ar->w && h == ar->h) return;
    vkDeviceWaitIdle(RawRendererRef()->vulkan.core.general.interface);
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        VUTIL_DestroyImage(ar->images[i]);
        ar->w = w;
        ar->h = h;
        ar->size = w*h;
        VUTIL_CreateImage(
            w, h, 1,
            VK_SAMPLE_COUNT_1_BIT,
            (VkFormat)(ar->format),
            VK_IMAGE_TILING_OPTIMAL,
            ar->readable ? (VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) : (VK_IMAGE_USAGE_STORAGE_BIT),
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT,
            &(ar->images[i]));
        VUTIL_TransitionImageLayout(
            ar->images[i].image,
            (VkFormat)(ar->format),
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_GENERAL,
            1);
        if (ar->readable) {
            VUTIL_DestroyBuffer(ar->bridges[i]);
            VUTIL_CreateBuffer(
                ar->size * BytesPerPixel(ar->format),
                VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
                &(ar->bridges[i]));
            vkMapMemory(RawRendererRef()->vulkan.core.general.interface, ar->bridges[i].memory, 0, VK_WHOLE_SIZE, 0, &(ar->mapped[i]));
        }
    }
}

BOOL FindAndUpdateSingleSSBO(const char* name, void* src, size_t fill, size_t capacity) {
    if (!ResourceExists(name)) {
        logerror("Unable to find SSBO for resource \"%s\" - are you sure it has been registered?", name);
        return FALSE;
    }
    UpdateSingleSSBO(FindResource(name), src, fill, capacity);
    return TRUE;
}

void UpdateSingleSSBO(VulkanResourceHandle handle, void* src, size_t fill, size_t capacity) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(g_resources.data[handle].type == STORAGE_BUFFER && !g_resources.data[handle].multiple, "Cannot resize resource \"%u\", it is not a single SSBO", handle);
    EZ_ASSERT(g_resources.data[handle].writeable, "Cannot update resource \"%u\", it is not writable!", handle);
    EZ_ASSERT(fill <= capacity, "Cannot upload %zu bytes into resource \"%u\" with a capacity of %zu bytes", fill, handle, capacity);
    EZ_ASSERT(g_syncer.open, "Cannot upload data into resource \"%u\" - resource updates have not been opened!", handle);
    AbstractedResource* ar = &(g_resources.data[handle]);
    if (capacity != ar->size) {
        ar->size = capacity;
        if (!g_syncer.resizing) {
            g_syncer.resizing = TRUE;
            if (g_syncer.transferring) VUTIL_EndTransferCommands();
            g_syncer.transferring = TRUE;
            VUTIL_BeginTransferCommands();
            vkDeviceWaitIdle(RawRendererRef()->vulkan.core.general.interface);
        }
        VUTIL_DestroyBuffer(ar->single);
        VUTIL_CreateStorageBuffer(ar->size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &(ar->single));
    } else if (!g_syncer.transferring) {
        g_syncer.transferring = TRUE;
        VUTIL_BeginTransferCommands();
    }
    if (fill == 0) return;
    if (!VUTIL_AsyncCopyHostToBuffer(src, fill, capacity, ar->single.buffer)) {
        logerror("An error occured while trying to AsyncCopyHostToBuffer for a single SSBO");
        return;
    }
    ARRLIST_VkBufferMemoryBarrier_add(&(g_syncer.barriers), (VkBufferMemoryBarrier) {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .buffer = ar->single.buffer,
        .size = VK_WHOLE_SIZE
    });
}

BOOL FindAndResizeSingleSSBO(const char* name, size_t size) {
    if (!ResourceExists(name)) {
        logerror("Unable to find SSBO for resource \"%s\" - are you sure it has been registered?", name);
        return FALSE;
    }
    ResizeSingleSSBO(FindResource(name), size);
    return TRUE;
}

void ResizeSingleSSBO(VulkanResourceHandle handle, size_t size) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(g_resources.data[handle].type == STORAGE_BUFFER && !g_resources.data[handle].multiple, "Cannot resize resource \"%u\", it is not a single SSBO", handle);
    AbstractedResource* ar = &(g_resources.data[handle]);
    if (ar->size == size) return;
    ar->size = size;
    if (g_syncer.open && !g_syncer.resizing) {
        g_syncer.resizing = TRUE;
        if (g_syncer.transferring) VUTIL_EndTransferCommands();
        g_syncer.transferring = TRUE;
        VUTIL_BeginTransferCommands();
        vkDeviceWaitIdle(RawRendererRef()->vulkan.core.general.interface);
    }
    VUTIL_DestroyBuffer(ar->single);
    VUTIL_CreateStorageBuffer(ar->size, ar->usage_plus, &(ar->single));
}

BOOL FindAndResizeSSBOs(const char* name, size_t size) {
    if (!ResourceExists(name)) {
        logerror("Unable to find SSBO for resource \"%s\" - are you sure it has been registered?", name);
        return FALSE;
    }
    ResizeSSBOs(FindResource(name), size);
    return TRUE;
}

void ResizeSSBOs(VulkanResourceHandle handle, size_t size) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(g_resources.data[handle].type == STORAGE_BUFFER && g_resources.data[handle].multiple, "Cannot resize resource \"%u\", it is not a multi-frame SSBO", handle);
    AbstractedResource* ar = &(g_resources.data[handle]);
    if (ar->size == size) return;
    ar->size = size;
    if (g_syncer.open && !g_syncer.resizing) {
        g_syncer.resizing = TRUE;
        if (g_syncer.transferring) VUTIL_EndTransferCommands();
        g_syncer.transferring = TRUE;
        VUTIL_BeginTransferCommands();
        vkDeviceWaitIdle(RawRendererRef()->vulkan.core.general.interface);
    }
    for (size_t i = 0; i < CPUSWAP_LENGTH; i++) {
        VUTIL_DestroyBuffer(ar->buffers[i]);
        VUTIL_CreateStorageBuffer(ar->size, ar->usage_plus, &(ar->buffers[i]));
        if (ar->readable) {
            VUTIL_DestroyBuffer(ar->bridges[i]);
            VUTIL_CreateBuffer(
                size,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT | ar->usage_plus,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
                &(ar->bridges[i]));
            vkMapMemory(RawRendererRef()->vulkan.core.general.interface, ar->bridges[i].memory, 0, VK_WHOLE_SIZE, 0, &(ar->mapped[i]));
        }
    }
}

BOOL FindAndBindUpdateSingleSSBO(const char* name, void** srcptr, SchrodingBool onupdate, SchrodingRef size, SchrodingRef maxsize, size_t stride) {
    if (!ResourceExists(name)) {
        logerror("Unable to find resource \"%s\" - are you sure it has been registered?", name);
        return FALSE;
    }
    BindUpdateSingleSSBO(FindResource(name), srcptr, onupdate, size, maxsize, stride);
    return TRUE;
}

void BindUpdateSingleSSBO(VulkanResourceHandle handle, void** srcptr, SchrodingBool onupdate, SchrodingRef size, SchrodingRef maxsize, size_t stride) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(g_resources.data[handle].type == STORAGE_BUFFER && !g_resources.data[handle].multiple, "Cannot bind update resource \"%u\", it is not a single SSBO", handle);
    EZ_ASSERT(g_resources.data[handle].writeable, "Cannot bind update resource \"%u\", it is not writable!", handle);
    EZ_ASSERT(!g_resources.data[handle].bound, "Cannot bind update resource \"%u\", it is already bound!", handle);
    AbstractedResource* ar = &(g_resources.data[handle]);
    ar->bound = TRUE;
    ar->binding.src = srcptr;
    ar->binding.evaluator = onupdate;
    ar->binding.size = size;
    ar->binding.maxsize = maxsize;
    ar->binding.stride = stride;
    ar->binding.type = UPDATE_BIND;
    ARRLIST_VulkanResourceHandle_add(&g_bound, handle);
}

BOOL FindAndBindResizeSingleSSBO(const char* name, SchrodingBool onupdate, SchrodingRef size, size_t stride) {
    if (!ResourceExists(name)) {
        logerror("Unable to find resource \"%s\" - are you sure it has been registered?", name);
        return FALSE;
    }
    BindResizeSingleSSBO(FindResource(name), onupdate, size, stride);
    return TRUE;
}

void BindResizeSingleSSBO(VulkanResourceHandle handle, SchrodingBool onupdate, SchrodingRef size, size_t stride) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(g_resources.data[handle].type == STORAGE_BUFFER && !g_resources.data[handle].multiple, "Cannot bind update resource \"%u\", it is not a single SSBO", handle);
    EZ_ASSERT(!g_resources.data[handle].bound, "Cannot bind update resource \"%u\", it is already bound!", handle);
    AbstractedResource* ar = &(g_resources.data[handle]);
    ar->bound = TRUE;
    ar->binding.evaluator = onupdate;
    ar->binding.size = size;
    ar->binding.maxsize = size;
    ar->binding.stride = stride;
    ar->binding.type = RESIZE_BIND;
    ARRLIST_VulkanResourceHandle_add(&g_bound, handle);
}

BOOL FindAndBindWriteSampler3D(const char* name, void** srcptr, SchrodingBool onupdate, SchrodingRef w, SchrodingRef l, SchrodingRef h) {
    if (!ResourceExists(name)) {
        logerror("Unable to find resource \"%s\" - are you sure it has been registered?", name);
        return FALSE;
    }
    BindWriteSampler3D(FindResource(name), srcptr, onupdate, w, l, h);
    return TRUE;
}

void BindWriteSampler3D(VulkanResourceHandle handle, void** srcptr, SchrodingBool onupdate, SchrodingRef w, SchrodingRef l, SchrodingRef h) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(g_resources.data[handle].type == IMAGE_SAMPLER, "Cannot bind update resource \"%u\", it is not an image sampler", handle);
    EZ_ASSERT(!g_resources.data[handle].bound, "Cannot bind update resource \"%u\", it is already bound!", handle);
    AbstractedResource* ar = &(g_resources.data[handle]);
    ar->bound = TRUE;
    ar->binding.src = srcptr;
    ar->binding.evaluator = onupdate;
    ar->binding.w = w;
    ar->binding.l = l;
    ar->binding.h = h;
    ar->binding.type = UPDATE_BIND;
    ARRLIST_VulkanResourceHandle_add(&g_bound, handle);
}

VulkanResourceMapping FindAndReadResource(const char* name) {
    if (!ResourceExists(name)) {
        logerror("Unable to find resource \"%s\" - are you sure it has been registered?", name);
        return NULL;
    }
    return ReadResource(FindResource(name));
}

VulkanResourceMapping ReadResource(VulkanResourceHandle handle) {
    EZ_ASSERT(handle < g_resources.size, "Invalid resource handle \"%u\" detected!", handle);
    EZ_ASSERT(g_resources.data[handle].readable, "Cannot read resource \"%u\", it is not readable!", handle);
    EZ_ASSERT(g_syncer.reading, "Cannot read resources outside of the reading window!");
    return g_resources.data[handle].mapped[g_syncer.readslot];
}

void OpenResourceUpdates() {
    EZ_ASSERT(!g_syncer.open, "Resource writing is already open!");
    g_syncer.resizing = FALSE;
    g_syncer.transferring = FALSE;
    g_syncer.open = TRUE;
}

void CloseResourceUpdates() {
    g_syncer.open = FALSE;
    if (g_syncer.transferring) VUTIL_EndTransferCommands();
    if (g_syncer.resizing) RefreshAllShaders();
}

void FlushTransferBarriers(VkCommandBuffer command) {
    VulkanFamilyGroup families = VUTIL_FindQueueFamilies(RawRendererRef()->vulkan.core.general.gpu);
    for (size_t i = 0; i < g_syncer.barriers.size; i++) {
        g_syncer.barriers.data[i].srcQueueFamilyIndex = families.transfer.value;
        g_syncer.barriers.data[i].dstQueueFamilyIndex = families.graphics.value;
    }
    if (g_syncer.barriers.size > 0) {
        vkCmdPipelineBarrier(
            command,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0, 0, NULL,
            (uint32_t)(g_syncer.barriers.size),
            g_syncer.barriers.data,
            0, NULL);
        ARRLIST_VkBufferMemoryBarrier_clear(&(g_syncer.barriers));
    }
}

void StageReadableBarriers(VkCommandBuffer command) {
    for (size_t i = 0; i < g_readables.size; i++) {
        AbstractedResource* ar = &(g_resources.data[g_readables.data[i]]);
        EZ_ASSERT(ar->readable, "Unable to stage resource \"%u\" because it is not readable", g_readables.data[i]);
        switch (ar->type) {
            case STORAGE_IMAGE: {
                VkImageMemoryBarrier imgBarrier = {0};
                imgBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                imgBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                imgBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                imgBarrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
                imgBarrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
                imgBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                imgBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                imgBarrier.image = ar->images[RawRendererRef()->swapchain.index].image;
                imgBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                imgBarrier.subresourceRange.baseMipLevel = 0;
                imgBarrier.subresourceRange.levelCount = 1;
                imgBarrier.subresourceRange.baseArrayLayer = 0;
                imgBarrier.subresourceRange.layerCount = 1;
                vkCmdPipelineBarrier(
                    command,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                    0, 0, NULL, 0, NULL, 1, &imgBarrier);
                VkBufferImageCopy region = { 0 };
                region.bufferOffset = 0;
                region.bufferRowLength = 0;
                region.bufferImageHeight = 0;
                region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                region.imageSubresource.mipLevel = 0;
                region.imageSubresource.baseArrayLayer = 0;
                region.imageSubresource.layerCount = 1;
                region.imageOffset = (VkOffset3D){ 0, 0, 0 };
                region.imageExtent = (VkExtent3D){ ar->w, ar->h, 1 };
                vkCmdCopyImageToBuffer(
                    command,
                    ar->images[RawRendererRef()->swapchain.index].image,
                    VK_IMAGE_LAYOUT_GENERAL, ar->bridges[RawRendererRef()->swapchain.index].buffer, 1, &region);
            } break;
            case STORAGE_BUFFER: {
                VkBufferMemoryBarrier bufferBarrier = {0};
                bufferBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
                bufferBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                bufferBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                bufferBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                bufferBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                bufferBarrier.buffer = ar->buffers[RawRendererRef()->swapchain.index].buffer;
                bufferBarrier.offset = 0;
                bufferBarrier.size = ar->size;
                vkCmdPipelineBarrier(
                    command,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                    0, 0, NULL, 1, &bufferBarrier, 0, NULL);
                VkBufferCopy copyRegion = {0};
                copyRegion.srcOffset = 0;
                copyRegion.dstOffset = 0;
                copyRegion.size = ar->size;
                vkCmdCopyBuffer(
                    command,
                    ar->buffers[RawRendererRef()->swapchain.index].buffer,
                    ar->bridges[RawRendererRef()->swapchain.index].buffer, 1, &copyRegion);
            } break;
            default: EZ_ASSERT(FALSE, "Unhandled reading type detected");
        }
    }
}

void OpenReadableResources() {
    EZ_ASSERT(!g_syncer.reading, "Resource reading is already open!");
    g_syncer.readslot = (RawRendererRef()->swapchain.index + 1) % CPUSWAP_LENGTH;
    VkMappedMemoryRange* invalidations = EZ_ALLOC(g_readables.size, sizeof(VkMappedMemoryRange));
    for (size_t i = 0; i < g_readables.size; i++) {
        AbstractedResource* ar = &(g_resources.data[g_readables.data[i]]);
        EZ_ASSERT(ar->readable, "Unable to stage resource \"%u\" because it is not readable", g_readables.data[i]);
        invalidations[i].sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        invalidations[i].memory = ar->bridges[g_syncer.readslot].memory;
        invalidations[i].offset = 0;
        invalidations[i].size = VK_WHOLE_SIZE;
    }
    vkInvalidateMappedMemoryRanges(RawRendererRef()->vulkan.core.general.interface, g_readables.size, invalidations);
    EZ_FREE(invalidations);
    g_syncer.reading = TRUE;
}

void CloseReadableResources() {
    g_syncer.reading = FALSE;
}

void SyncBoundResources() {
    if (g_bound.size == 0) return;
    BOOL* triggered = EZ_ALLOC(g_bound.size, sizeof(BOOL));
    for (size_t i = 0; i < g_bound.size; i++) {
        EZ_ASSERT(g_bound.data[i] < g_resources.size, "Resource \"%u\" out of bounds", g_bound.data[i]);
        AbstractedResource* ar = &(g_resources.data[g_bound.data[i]]);
        EZ_ASSERT(ar->bound, "Cannot sync resource \"%u\" because it is not explicitly bound!", g_bound.data[i]);
        triggered[i] = BindingTriggered(&(ar->binding));
    }
    for (size_t i = 0; i < g_bound.size; i++) {
        if (!triggered[i]) continue;
        AbstractedResource* ar = &(g_resources.data[g_bound.data[i]]);
        ResourceBinding* binding = &(ar->binding);
        switch (binding->type) {
            case UPDATE_BIND: {
                if (ar->type == STORAGE_BUFFER && !ar->multiple) {
                    UpdateSingleSSBO(
                        g_bound.data[i],
                        *(binding->src),
                        binding->stride * (binding->size.reference ? *((size_t*)(binding->size.value)) : (size_t)(binding->size.value)),
                        binding->stride * (binding->maxsize.reference ? *((size_t*)(binding->maxsize.value)) : (size_t)(binding->maxsize.value)));
                } else if (ar->type == IMAGE_SAMPLER) {
                    WriteImageSampler3D(
                        g_bound.data[i],
                        *(binding->src),
                        binding->w.reference ? *((size_t*)(binding->w.value)) : (size_t)(binding->w.value),
                        binding->l.reference ? *((size_t*)(binding->l.value)) : (size_t)(binding->l.value),
                        binding->h.reference ? *((size_t*)(binding->h.value)) : (size_t)(binding->h.value));
                } else {
                    EZ_ASSERT(FALSE, "Unhandled resrouce type bound");
                }
            } break;
            case RESIZE_BIND: {
                if (ar->type == STORAGE_BUFFER && !ar->multiple) {
                    ResizeSingleSSBO(
                        g_bound.data[i],
                        binding->stride * (binding->size.reference ? *((size_t*)(binding->size.value)) : (size_t)(binding->size.value)));
                } else {
                    EZ_ASSERT(FALSE, "Unhandled resrouce type bound");
                }
            } break;
            default: EZ_ASSERT(FALSE, "Unhandled bind type detected");
        }
    }
    for (size_t i = 0; i < g_bound.size; i++) {
        ResourceBinding* binding = &(g_resources.data[g_bound.data[i]].binding);
        if (triggered[i] && binding->evaluator.evaluate) binding->evaluator.value.evaluator(TRUE);
    }
    for (size_t i = 0; i < g_bound.size; i++) {
        ResourceBinding* binding = &(g_resources.data[g_bound.data[i]].binding);
        if (triggered[i] && !binding->evaluator.evaluate && binding->evaluator.value.raw) *(binding->evaluator.value.raw) = FALSE;
    }
    EZ_FREE(triggered);
}

VulkanBoundVariable GetResourceVariable(const char* name, VariableUsageType usage, size_t frame) {
    VulkanResourceHandle handle = FindResource(name);
    EZ_ASSERT(handle < g_resources.size, "Invalid resource name \"%s\"! Are you sure it was registered?", name);
    AbstractedResource* ar = &(g_resources.data[handle]);
    VulkanBoundVariable var = { 0 };
    var.handle = handle;
    var.usage = usage;
    var.type = ar->type;
    var.data.reference = TRUE;
    if (strlen(name) > MAX_BOUND_VARIABLE_NAME) EZ_ASSERT("Resource variable name \"%s\" is too long!", name);
    strcpy(var.name, name);
    switch (ar->type) {
        case UNIFORM_BUFFER: {
            var.data.value = &(FindResourceBuffers(name)[frame].buffer);
        } break;
        case IMAGE_SAMPLER: {
            var.data.value = FindResourceImageSampler(name);
        } break;
        case STORAGE_BUFFER: {
            if (ar->multiple) {
				var.data.value = &(FindResourceBuffers(name)[frame].buffer);
            } else {
				var.data.value = &(FindResourceBuffers(name)->buffer);
            }
        } break;
        case STORAGE_IMAGE: {
			var.data.value = &(FindResourceImages(name)[frame].view);
        } break;
        default: EZ_ASSERT(FALSE, "Unhandled resource variable type detected!");
    }
    return var;
}

size_t ResourceBytes(VulkanResourceHandle handle) {
    if (handle >= g_resources.size) return 0;
    AbstractedResource* ar = &(g_resources.data[handle]);
    switch (ar->type) {
        case STORAGE_IMAGE: return ar->size * BytesPerPixel(ar->format) * CPUSWAP_LENGTH; // size counts pixels
        case IMAGE_SAMPLER: return ar->size * sizeof(float); // size counts voxels
        case UNIFORM_BUFFER: return ar->size * CPUSWAP_LENGTH;
        case STORAGE_BUFFER: return ar->multiple ? ar->size * CPUSWAP_LENGTH : ar->size;
        default: return ar->size;
    }
}

void DestroyVulkanResources() {
    for (size_t i = 0; i < g_resources.size; i++) {
        AbstractedResource ar = g_resources.data[i];
        for (size_t j = 0; j < CPUSWAP_LENGTH; j++) {
            switch (ar.type) {
                case UNIFORM_BUFFER: {
                    VUTIL_DestroyBuffer(ar.buffers[j]);
                } break;
                case IMAGE_SAMPLER: if (j == 0) {
                    VUTIL_DestroyImage(ar.sampler.image);
                    vkDestroySampler(RawRendererRef()->vulkan.core.general.interface, ar.sampler.sampler, NULL);
                } break;
                case STORAGE_IMAGE: {
                    VUTIL_DestroyImage(ar.images[j]);
                    if (ar.readable) VUTIL_DestroyBuffer(ar.bridges[j]);
                } break;
                case STORAGE_BUFFER: if (!ar.multiple && j == 0) {
                    VUTIL_DestroyBuffer(ar.single);
                } else if (ar.multiple) {
                    VUTIL_DestroyBuffer(ar.buffers[j]);
                    if (ar.readable) VUTIL_DestroyBuffer(ar.bridges[j]);
                } break;
                default: break;
            }
        }
    }
    ARRLIST_VkBufferMemoryBarrier_clear(&(g_syncer.barriers));
    ARRLIST_AbstractedResource_clear(&g_resources);
    ARRLIST_VulkanResourceHandle_clear(&g_bound);
    ARRLIST_VulkanResourceHandle_clear(&g_readables);
    HASHMAP_ResourceMap_clear(&g_resource_mapping);
}
