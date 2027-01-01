#pragma once
#include <vulkan/vulkan.h>

#include <cstdint>
#include <vector>

#include "block_textures.h"
#include "chunk_meshes.h"
#include "core/math.h"
#include "core/ui.h"
#include "pipelines.h"
#include "swapchain.h"

struct CameraParams {
    Mat4 viewProj;  // sem pré-rotação (o renderer aplica)
    Vec3 position;
    float fogEnd = 100.0f;
    float fogStart = 0.55f;  // fração de fogEnd onde a névoa começa
    float fogColor[3] = {0.62f, 0.78f, 0.98f};
};

// Renderer Vulkan 1.0 voltado a GPUs mobile (Mali/Adreno):
//  - profundidade transitória (LAZILY_ALLOCATED, fica na memória do tile)
//  - pré-rotação do swapchain (evita rotação pelo compositor no Android)
//  - um index buffer compartilhado para todos os quads
//  - frustum culling por chunk
class Renderer {
public:
    static constexpr int kFramesInFlight = 2;

    bool createInstance(const std::vector<const char*>& platformExtensions, bool enableValidation) {
        return gpu_.createInstance(platformExtensions, enableValidation);
    }
    VkInstance instance() const { return gpu_.instance; }

    // Recebe uma surface já criada pela plataforma. Cria o device na primeira vez.
    // fallbackWidth/Height: usado se o driver não informar currentExtent.
    bool attachSurface(VkSurfaceKHR surface, uint32_t fallbackWidth, uint32_t fallbackHeight);
    void detachSurface();  // Android: janela destruída (app em segundo plano)
    bool hasSurface() const { return sc_.surface != VK_NULL_HANDLE; }
    void notifyResize(uint32_t fallbackWidth, uint32_t fallbackHeight);

    void uploadBlockTextures(const std::vector<std::vector<uint32_t>>& mipLevels, uint32_t layers) {
        textures_.upload(gpu_, mipLevels, layers);
    }

    // Ciclo do frame: beginFrame() -> (uploads de malha) -> endFrame().
    bool beginFrame();
    void endFrame(const CameraParams& cam, const std::vector<UiVertex>& ui);

    // verts: quads opacos primeiro, depois os de água (ver buildChunkMesh).
    void uploadChunkMesh(int64_t key, int cx, int cz, const std::vector<ChunkVertex>& verts, uint32_t opaqueQuads) {
        chunks_.upload(gpu_, frames_[frameIndex_].garbage, key, cx, cz, verts, opaqueQuads);
    }
    void freeChunkMesh(int64_t key) { chunks_.free(frames_[frameIndex_].garbage, key); }

    // Tamanho lógico (orientação atual da tela) — usar para aspect ratio e UI.
    float logicalWidth() const { return static_cast<float>(sc_.logicalExtent.width); }
    float logicalHeight() const { return static_cast<float>(sc_.logicalExtent.height); }

    uint32_t lastDrawnChunks() const { return lastDrawnChunks_; }
    uint32_t validationErrors() const { return gpu_.validationErrors; }

    void shutdown();

private:
    struct Frame {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore imageAvailable = VK_NULL_HANDLE;
        Buffer uiBuffer;
        std::vector<Buffer> garbage;  // liberado quando este slot voltar a ser usado
    };

    void createFrames();
    bool createSwapchain();
    void recordFrame(Frame& f, uint32_t imageIndex, const CameraParams& cam, const std::vector<UiVertex>& ui);

    Gpu gpu_;
    Swapchain sc_;
    Pipelines pipes_;
    BlockTextures textures_;
    ChunkMeshes chunks_;

    Frame frames_[kFramesInFlight];
    uint32_t frameIndex_ = 0;
    uint32_t currentImage_ = 0;
    bool frameActive_ = false;
    uint32_t lastDrawnChunks_ = 0;
};
