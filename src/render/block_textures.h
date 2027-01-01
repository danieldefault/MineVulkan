#pragma once
#include "gpu.h"

// Texture array dos blocos + sampler + descriptor set.
struct BlockTextures {
    Image image;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;

    void create(const Gpu& gpu);
    void upload(const Gpu& gpu, const std::vector<std::vector<uint32_t>>& mipLevels, uint32_t layers);
    void destroy(const Gpu& gpu);
};
