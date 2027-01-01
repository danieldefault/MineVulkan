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
    bool dirty = false;  // recriar no próximo beginFrame
    bool lost = false;   // a surface morreu: só uma nova resolve (ver checkLost)

    void pickDepthFormat(const Gpu& gpu);
    // Reaproveita `handle` como oldSwapchain. false: surface perdida (lost) ou falha passageira
    // (janela sem área), a tentar de novo.
    bool create(const Gpu& gpu);
    void destroyTargets(const Gpu& gpu);  // tudo que depende do tamanho; mantém handle e renderPass
    void destroySurface(const Gpu& gpu);  // targets + handle + surface; funciona sem device

    // Se r significa que a surface morreu, marca lost (logando na primeira vez) e retorna true.
    bool checkLost(VkResult r, const char* call);
    // Consulta a surface e marca dirty se o transform ou o tamanho mudou desde create().
    void refreshDirty(const Gpu& gpu);

private:
    VkSurfaceTransformFlagBitsKHR transform_ = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;  // usado em create()

    void createRenderPass(const Gpu& gpu);
};
