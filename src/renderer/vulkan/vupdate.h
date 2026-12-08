#ifndef VUPDATE_H
#define VUPDATE_H

#include "renderer/vulkan/vstructs.h"

void VUPDT_Subsurface(VulkanDataBuffer* gsss);

void VUPDT_Textures(VulkanDataBuffer* textures);

void VUPDT_Simulation(VulkanFluidSimulation* vfs);

void VUPDT_Emissives(VulkanDataBuffer* emissives);

void VUPDT_Aliases(VulkanDataBuffer* aliases);

void VUPDT_RecordCommand(VkCommandBuffer command);

void VUPDT_DescriptorSets(VulkanDescriptors* descriptors);

void VUPDT_DescriptorSetsAll(VulkanDescriptors* descriptors);

#endif
