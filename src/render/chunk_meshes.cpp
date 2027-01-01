#include "chunk_meshes.h"

#include <algorithm>
#include <cstddef>
#include <cstring>

#include "core/log.h"
#include "core/terrain.h"
#include "renderer.h"

void ChunkMeshes::create(const Gpu& gpu) {
    // Índices compartilhados: pior caso de um chunk (tabuleiro de xadrez 3D).
    maxQuads_ = CHUNK_VOLUME * 3;
    indexBuffer_ = gpu.createBuffer(static_cast<VkDeviceSize>(maxQuads_) * 6 * sizeof(uint32_t),
                                    VK_BUFFER_USAGE_INDEX_BUFFER_BIT, true);
    auto* idx = static_cast<uint32_t*>(indexBuffer_.mapped);
    for (uint32_t q = 0; q < maxQuads_; ++q) {
        uint32_t b = q * 4;
        idx[q * 6 + 0] = b; idx[q * 6 + 1] = b + 1; idx[q * 6 + 2] = b + 2;
        idx[q * 6 + 3] = b + 2; idx[q * 6 + 4] = b + 3; idx[q * 6 + 5] = b;
    }
}

void ChunkMeshes::destroy(const Gpu& gpu) {
    for (auto& kv : meshes_) gpu.destroyBuffer(kv.second.vb);
    meshes_.clear();
    gpu.destroyBuffer(indexBuffer_);
}

void ChunkMeshes::upload(const Gpu& gpu, std::vector<Buffer>& garbage, int cx, int cz, const ChunkMesh& mesh) {
    const int64_t key = chunkKey(cx, cz);
    free(garbage, key);
    const std::vector<ChunkVertex>& verts = mesh.verts;
    if (verts.empty()) return;
    uint32_t quads = static_cast<uint32_t>(verts.size() / 4);
    if (quads > maxQuads_) {
        LOGE("Chunk com %u quads excede o limite %u", quads, maxQuads_);
        return;
    }
    GpuMesh m;
    m.vb = gpu.createBuffer(verts.size() * sizeof(ChunkVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, true);
    std::memcpy(m.vb.mapped, verts.data(), verts.size() * sizeof(ChunkVertex));
    m.opaqueQuads = std::min(mesh.opaqueQuads, quads);
    m.waterQuads = quads - m.opaqueQuads;
    m.cx = cx;
    m.cz = cz;
    uint8_t minY = 255, maxY = 0;
    for (const auto& v : verts) {
        minY = std::min(minY, v.y);
        maxY = std::max(maxY, v.y);
    }
    m.minY = minY;
    m.maxY = maxY;
    meshes_[key] = m;
}

void ChunkMeshes::free(std::vector<Buffer>& garbage, int64_t key) {
    auto it = meshes_.find(key);
    if (it == meshes_.end()) return;
    // Pode estar em uso por frames em voo: quem chama destrói depois.
    garbage.push_back(it->second.vb);
    meshes_.erase(it);
}

uint32_t ChunkMeshes::draw(VkCommandBuffer cmd, const Pipelines& pipes, VkDescriptorSet textures,
                           const CameraParams& cam, const Rot2& preRotation) {
    Mat4 vp = rot2ToMat4(preRotation) * cam.viewProj;
    Frustum frustum = Frustum::fromMatrix(cam.viewProj);
    VoxelPush push{};
    std::memcpy(push.viewProj, vp.m, sizeof(push.viewProj));
    push.camPos[0] = cam.position.x;
    push.camPos[1] = cam.position.y;
    push.camPos[2] = cam.position.z;
    push.camPos[3] = cam.fogEnd;
    std::memcpy(push.fogColor, cam.fogColor, sizeof(cam.fogColor));
    push.fogColor[3] = cam.fogStart;
    const VkShaderStageFlags stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes.voxel);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes.voxelLayout, 0, 1, &textures, 0, nullptr);
    vkCmdBindIndexBuffer(cmd, indexBuffer_.buffer, 0, VK_INDEX_TYPE_UINT32);
    vkCmdPushConstants(cmd, pipes.voxelLayout, stages, 0, sizeof(VoxelPush), &push);
    // Frente para trás: o early-Z descarta fragmentos escondidos antes do fragment shader
    // (menos overdraw, que pesa em GPUs mobile).
    drawList_.clear();
    for (const auto& kv : meshes_) {
        const GpuMesh& m = kv.second;
        // A subtração em int mantém os floats pequenos (e exatos) longe de (0, 0).
        Vec3 mn(static_cast<float>(m.cx * CHUNK_SIZE - cam.originX), m.minY,
                static_cast<float>(m.cz * CHUNK_SIZE - cam.originZ));
        Vec3 mx(mn.x + CHUNK_SIZE, m.maxY, mn.z + CHUNK_SIZE);
        if (!frustum.aabbVisible(mn, mx)) continue;
        // Além de fogEnd todo fragmento sai na cor da névoa, que é a cor de limpeza da tela.
        if (aabbDistance2(cam.position, mn, mx) >= cam.fogEnd * cam.fogEnd) continue;
        float dx = mn.x + CHUNK_SIZE * 0.5f - cam.position.x, dz = mn.z + CHUNK_SIZE * 0.5f - cam.position.z;
        drawList_.push_back({dx * dx + dz * dz, mn.x, mn.z, &m});
    }
    std::sort(drawList_.begin(), drawList_.end(), [](const DrawItem& a, const DrawItem& b) { return a.dist2 < b.dist2; });
    auto drawRange = [&](const DrawItem& d, uint32_t firstQuad, uint32_t quads) {
        float origin[4] = {d.x, 0.0f, d.z, static_cast<float>(SEA_LEVEL) + 0.875f};
        vkCmdPushConstants(cmd, pipes.voxelLayout, stages, offsetof(VoxelPush, chunkOrigin), sizeof(origin), origin);
        VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &d.mesh->vb.buffer, &offset);
        // O índice compartilhado aponta para o quad q nos vértices 4q..4q+3: basta pular índices.
        vkCmdDrawIndexed(cmd, quads * 6, 1, firstQuad * 6, 0, 0);
    };
    for (const DrawItem& d : drawList_)
        if (d.mesh->opaqueQuads) drawRange(d, 0, d.mesh->opaqueQuads);
    // Água depois de todo o opaco, de trás para frente (blend correto entre chunks).
    bool waterBound = false;
    for (auto it = drawList_.rbegin(); it != drawList_.rend(); ++it) {
        const GpuMesh& m = *it->mesh;
        if (!m.waterQuads) continue;
        if (!waterBound) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes.water);
            waterBound = true;
        }
        drawRange(*it, m.opaqueQuads, m.waterQuads);
    }
    return static_cast<uint32_t>(drawList_.size());
}
