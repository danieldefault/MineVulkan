#pragma once
#include <unordered_map>

#include "core/mesher.h"
#include "gpu.h"
#include "pipelines.h"

struct CameraParams;
struct Rot2;

// Malhas dos chunks na GPU: upload, liberação adiada, culling, ordenação e desenho.
class ChunkMeshes {
public:
    void create(const Gpu& gpu);
    void destroy(const Gpu& gpu);
    void upload(const Gpu& gpu, std::vector<Buffer>& garbage, int64_t key, int cx, int cz,
                const std::vector<ChunkVertex>& verts, uint32_t opaqueQuads);
    void free(std::vector<Buffer>& garbage, int64_t key);
    // Retorna quantos chunks passaram no culling.
    uint32_t draw(VkCommandBuffer cmd, const Pipelines& pipes, VkDescriptorSet textures, const CameraParams& cam,
                  const Rot2& preRotation);

private:
    struct GpuMesh {
        Buffer vb;
        uint32_t opaqueQuads = 0, waterQuads = 0;
        int cx = 0, cz = 0;
        float minY = 0, maxY = 0;  // altura real da malha (AABB mais justa no culling)
    };
    struct DrawItem {
        float dist2;
        const GpuMesh* mesh;
    };
    Buffer indexBuffer_;
    uint32_t maxQuads_ = 0;
    std::unordered_map<int64_t, GpuMesh> meshes_;
    std::vector<DrawItem> drawList_;  // reaproveitado entre frames
};
