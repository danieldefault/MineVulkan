#pragma once
#include "core/math.h"
#include "gpu.h"

// Surface, swapchain, profundidade, framebuffers e o render pass (que só depende dos formatos daqui).
struct Swapchain {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR handle = VK_NULL_HANDLE;
    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkFormat colorFormat = VK_FORMAT_UNDEFINED;
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};         // dimensões do swapchain (orientação nativa)
    VkExtent2D logicalExtent{};  // orientação atual (após rotação)
    VkExtent2D fallbackExtent{};
    Rot2 preRotation;
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    std::vector<VkFramebuffer> framebuffers;
    std::vector<VkSemaphore> renderFinished;  // um por imagem
    Image depth;
    bool dirty = false;

    void pickDepthFormat(const Gpu& gpu);
    bool create(const Gpu& gpu);          // reaproveita `handle` como oldSwapchain
    void destroyTargets(const Gpu& gpu);  // tudo que depende do tamanho; mantém handle e renderPass
    void destroySurface(const Gpu& gpu);  // targets + handle + surface

private:
    void createRenderPass(const Gpu& gpu);
};
