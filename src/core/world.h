#pragma once
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include "chunk.h"
#include "terrain.h"

// Blocos alterados pelo jogador: chunk -> índice no chunk -> bloco.
using ChunkEdits = std::unordered_map<int, uint8_t>;
using WorldEdits = std::unordered_map<int64_t, ChunkEdits>;

// Chunks carregados + edições do jogador. Pertence à thread principal (sem locks):
// outras threads só usam terrain(), que é imutável.
class World {
public:
    explicit World(uint32_t seed) : terrain_(seed) {}
    World(const World&) = delete;  // o ChunkStreamer guarda referência ao terrain()
    World& operator=(const World&) = delete;

    const TerrainGenerator& terrain() const { return terrain_; }

    uint8_t getBlock(int x, int y, int z) const;  // chunk ausente => AR
    bool isSolidForPhysics(int x, int y, int z) const;  // chunk ausente => sólido (não cai no vazio)
    // false se y está fora do mundo ou o chunk não foi carregado. Bloco igual ao atual: true, sem edição.
    bool setBlock(int x, int y, int z, uint8_t b);
    // Remove o bloco; se houver água encostada (logo abaixo, só até SEA_LEVEL), o espaço vira
    // água (sem simular escoamento: só a célula aberta é preenchida).
    bool breakBlock(int x, int y, int z);

    Chunk* getChunk(int cx, int cz);
    const Chunk* getChunk(int cx, int cz) const;
    bool hasAllNeighbors(int cx, int cz) const;  // 3x3 presente (a malha precisa dele para faces e AO na borda)

    // Insere um chunk gerado por terrain().fill(), reaplicando as edições do jogador.
    // Se já existir um chunk nessa posição, mantém o existente e descarta o novo.
    // Não suja os vizinhos: eles só ganham malha com o 3x3 completo, e a geração é determinística.
    void insertChunk(std::unique_ptr<Chunk> chunk);
    void generateChunk(int cx, int cz);  // fill + insert, síncrono

    // Descarrega os chunks a mais de keepRadius (distância de Chebyshev) de (pcx, pcz).
    void unloadFar(int pcx, int pcz, int keepRadius);
    std::vector<int64_t> takeUnloaded();  // descarregados desde a última chamada

    int findSpawnY(int x, int z) const;  // primeiro y com espaço para o jogador acima do terreno

    const std::unordered_map<int64_t, std::unique_ptr<Chunk>>& chunks() const { return chunks_; }

    // Edições para o save. editRevision() muda a cada setBlock que altera um bloco.
    const WorldEdits& edits() const { return edits_; }
    uint64_t editRevision() const { return editRevision_; }
    // Restaura edições já validadas. Chamar antes de gerar qualquer chunk.
    void restoreEdits(WorldEdits edits) { edits_ = std::move(edits); }

private:
    void markDirty(int cx, int cz);

    TerrainGenerator terrain_;
    std::unordered_map<int64_t, std::unique_ptr<Chunk>> chunks_;
    std::vector<int64_t> unloaded_;
    WorldEdits edits_;
    uint64_t editRevision_ = 0;
};
