#pragma once
#include <cstdint>

#include "block.h"

constexpr int CHUNK_SIZE = 16;     // X e Z
constexpr int CHUNK_HEIGHT = 128;  // Y
constexpr int CHUNK_VOLUME = CHUNK_SIZE * CHUNK_SIZE * CHUNK_HEIGHT;

struct Chunk {
    int cx = 0, cz = 0;
    bool meshDirty = true;    // os blocos mudaram desde o último snapshot para malha
    uint32_t meshTicket = 0;  // último pedido de malha (0 = nenhum); resultado com outro ticket é obsoleto
    uint8_t blocks[CHUNK_VOLUME] = {};

    static int index(int x, int y, int z) { return (y * CHUNK_SIZE + z) * CHUNK_SIZE + x; }
    uint8_t get(int x, int y, int z) const { return blocks[index(x, y, z)]; }
    void set(int x, int y, int z, uint8_t b) { blocks[index(x, y, z)] = b; }
};

inline int floorDiv(int a, int b) { return (a >= 0) ? a / b : -((-a + b - 1) / b); }

inline int64_t chunkKey(int cx, int cz) {
    return static_cast<int64_t>((static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cz));
}
inline int chunkKeyX(int64_t key) { return static_cast<int32_t>(static_cast<uint64_t>(key) >> 32); }
inline int chunkKeyZ(int64_t key) { return static_cast<int32_t>(static_cast<uint32_t>(key)); }
