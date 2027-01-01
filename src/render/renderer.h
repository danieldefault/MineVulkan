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
    // Origem de renderização em blocos (múltipla de CHUNK_SIZE, perto da câmera). viewProj e
    // position são relativos a ela: em coordenadas absolutas o float32 treme longe de (0, 0).
    int originX = 0, originZ = 0;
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

    // Com enableValidation, a ausência da camada de validação é erro.
    bool createInstance(const std::vector<const char*>& platformExtensions, bool enableValidation) {
        return gpu_.createInstance(platformExtensions, enableValidation);
    }
    VkInstance instance() const { return gpu_.instance; }

    // Recebe uma surface já criada pela plataforma. Cria o device na primeira vez.
    // fallbackWidth/Height: usado se o driver não informar currentExtent.
    // Retorna false só em falha definitiva (sem GPU/fila compatível); falha passageira ao criar
    // o swapchain é tentada de novo em beginFrame().
    bool attachSurface(VkSurfaceKHR surface, uint32_t fallbackWidth, uint32_t fallbackHeight);
    void detachSurface();  // Android: janela destruída (app em segundo plano)
    bool hasSurface() const { return sc_.surface != VK_NULL_HANDLE; }
    // A surface morreu (SURFACE_LOST ou NATIVE_WINDOW_IN_USE): beginFrame() passa a retornar false até a
    // plataforma chamar detachSurface() e attachSurface() com uma surface nova.
    bool surfaceLost() const { return sc_.lost; }
    void notifyResize(uint32_t fallbackWidth, uint32_t fallbackHeight);

    void uploadBlockTextures(const std::vector<std::vector<uint32_t>>& mipLevels, uint32_t layers) {
        textures_.upload(gpu_, mipLevels, layers);
    }

    // Ciclo do frame: beginFrame() -> (uploads de malha) -> endFrame().
    bool beginFrame();
    void endFrame(const CameraParams& cam, const std::vector<UiVertex>& ui);

    // Só entre beginFrame() e endFrame(), na thread de render: fora daí o buffer antigo iria
    // para a lixeira de um frame que a GPU pode ainda estar lendo (aborta com mensagem).
    void uploadChunkMesh(int cx, int cz, const ChunkMesh& mesh);
    void freeChunkMesh(int64_t key);

    // Tamanho lógico (orientação atual da tela) — usar para aspect ratio e UI.
    float logicalWidth() const { return static_cast<float>(sc_.logicalExtent.width); }
    float logicalHeight() const { return static_cast<float>(sc_.logicalExtent.height); }

    uint32_t lastDrawnChunks() const { return lastDrawnChunks_; }
    uint64_t presentedFrames() const { return presentedFrames_; }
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
    // Trata o resultado de acquire/present; true se a imagem foi aceita.
    bool checkPresentation(VkResult r, const char* call);
    void requireFrame(const char* call) const;  // aborta se não houver frame aberto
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
    bool checkGeometry_ = false;  // conferir no próximo beginFrame() se o swapchain ainda serve
    uint32_t lastDrawnChunks_ = 0;
    uint64_t presentedFrames_ = 0;
};
