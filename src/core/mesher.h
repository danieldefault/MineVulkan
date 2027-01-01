#pragma once
#include <cstdint>
#include <vector>

#include "chunk.h"

class World;

// 8 bytes por vértice (2x R8G8B8A8_UINT). Coordenadas locais ao chunk.
struct ChunkVertex {
    uint8_t x, y, z;
    uint8_t faceAo;  // bits 0-2: face, bits 3-4: AO (0 = mais escuro, 3 = sem oclusão)
    uint8_t layer;   // camada do texture array
    uint8_t u, v;    // 0 ou 1
    uint8_t flags;   // bit 0: vértice do topo da água (o shader rebaixa 1/8 de bloco)
                     // bit 1: face opaca encostada na água (escurece com a profundidade)
};
static_assert(sizeof(ChunkVertex) == 8, "ChunkVertex deve ter 8 bytes");

// Cópia dos blocos de um chunk com borda de 1 bloco dos 8 vizinhos. É tudo de que a malha
// precisa, então pode ser malhada em outra thread enquanto o World muda.
struct ChunkSnapshot {
    static constexpr int PX = CHUNK_SIZE + 2, PZ = CHUNK_SIZE + 2, PY = CHUNK_HEIGHT + 2;
    std::vector<uint8_t> blocks;  // PX*PY*PZ

    // x, z em [-1, CHUNK_SIZE]; y em [-1, CHUNK_HEIGHT]
    static int index(int x, int y, int z) { return ((y + 1) * PZ + (z + 1)) * PX + (x + 1); }
};

// Exige o 3x3 de chunks carregado (World::hasAllNeighbors).
ChunkSnapshot snapshotChunk(const World& world, int cx, int cz);

struct ChunkMesh {
    std::vector<ChunkVertex> verts;  // 4 por quad, na ordem do índice compartilhado (0,1,2, 2,3,0)
    uint32_t opaqueQuads = 0;        // quads opacos primeiro; o resto é água (passe translúcido)
};

ChunkMesh buildChunkMesh(const ChunkSnapshot& snap);  // função pura
