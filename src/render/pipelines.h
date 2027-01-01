#pragma once
#include <vulkan/vulkan.h>

// Posições relativas à origem de renderização; mesmo layout dos shaders voxel.*.
struct VoxelPush {
    float viewProj[16];
    float chunkOrigin[4];  // w = altura da superfície da água
    float camPos[4];       // w = distância final da névoa
    float fogColor[4];     // a = fração de camPos.w onde a névoa começa
};
static_assert(sizeof(VoxelPush) == 112, "push constant deve caber em 128 bytes");

struct UiPush {
    float scale[4];
    float rot[4];
};

struct Pipelines {
    VkPipelineLayout voxelLayout = VK_NULL_HANDLE, uiLayout = VK_NULL_HANDLE;
    VkPipeline voxel = VK_NULL_HANDLE, water = VK_NULL_HANDLE, ui = VK_NULL_HANDLE;
    VkFormat builtFor = VK_FORMAT_UNDEFINED;

    void createLayouts(VkDevice device, VkDescriptorSetLayout textureLayout);
    void build(VkDevice device, VkRenderPass renderPass, VkFormat colorFormat);  // no-op se o formato não mudou
    void destroy(VkDevice device);
};
