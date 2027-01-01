#include "world.h"

#include <algorithm>
#include <cstdlib>

Chunk* World::getChunk(int cx, int cz) {
    auto it = chunks_.find(chunkKey(cx, cz));
    return it == chunks_.end() ? nullptr : it->second.get();
}
const Chunk* World::getChunk(int cx, int cz) const {
    auto it = chunks_.find(chunkKey(cx, cz));
    return it == chunks_.end() ? nullptr : it->second.get();
}

uint8_t World::getBlock(int x, int y, int z) const {
    if (y < 0 || y >= CHUNK_HEIGHT) return BLOCK_AIR;
    const Chunk* c = getChunk(floorDiv(x, CHUNK_SIZE), floorDiv(z, CHUNK_SIZE));
    if (!c) return BLOCK_AIR;
    return c->get(x - c->cx * CHUNK_SIZE, y, z - c->cz * CHUNK_SIZE);
}

bool World::isSolidForPhysics(int x, int y, int z) const {
    if (y < 0) return true;
    if (y >= CHUNK_HEIGHT) return false;
    const Chunk* c = getChunk(floorDiv(x, CHUNK_SIZE), floorDiv(z, CHUNK_SIZE));
    if (!c) return true;
    return blockSolid(c->get(x - c->cx * CHUNK_SIZE, y, z - c->cz * CHUNK_SIZE));
}

void World::markDirty(int cx, int cz) {
    if (Chunk* c = getChunk(cx, cz)) c->meshDirty = true;
}

bool World::setBlock(int x, int y, int z, uint8_t b) {
    if (y < 0 || y >= CHUNK_HEIGHT) return false;
    int cx = floorDiv(x, CHUNK_SIZE), cz = floorDiv(z, CHUNK_SIZE);
    Chunk* c = getChunk(cx, cz);
    if (!c) return false;
    int lx = x - cx * CHUNK_SIZE, lz = z - cz * CHUNK_SIZE;
    if (c->get(lx, y, lz) == b) return true;
    c->set(lx, y, lz, b);
    c->meshDirty = true;
    edits_[chunkKey(cx, cz)][Chunk::index(lx, y, lz)] = b;
    ++editRevision_;
    // Vizinhos que enxergam este bloco (faces e AO, incluindo diagonais).
    int dx = (lx == 0) ? -1 : (lx == CHUNK_SIZE - 1 ? 1 : 0);
    int dz = (lz == 0) ? -1 : (lz == CHUNK_SIZE - 1 ? 1 : 0);
    if (dx) markDirty(cx + dx, cz);
    if (dz) markDirty(cx, cz + dz);
    if (dx && dz) markDirty(cx + dx, cz + dz);
    return true;
}

bool World::breakBlock(int x, int y, int z) {
    const int n[5][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, 1, 0}};
    // Água logo abaixo só sobe até o nível do mar: fecha furos em píeres sem empilhar água.
    bool water = y <= SEA_LEVEL && getBlock(x, y - 1, z) == BLOCK_WATER;
    for (const auto& d : n) water |= getBlock(x + d[0], y + d[1], z + d[2]) == BLOCK_WATER;
    return setBlock(x, y, z, water ? BLOCK_WATER : BLOCK_AIR);
}

bool World::hasAllNeighbors(int cx, int cz) const {
    for (int dz = -1; dz <= 1; ++dz)
        for (int dx = -1; dx <= 1; ++dx)
            if (!getChunk(cx + dx, cz + dz)) return false;
    return true;
}

void World::insertChunk(std::unique_ptr<Chunk> chunk) {
    const int64_t key = chunkKey(chunk->cx, chunk->cz);
    auto& slot = chunks_[key];
    if (slot) return;
    auto edits = edits_.find(key);
    if (edits != edits_.end())
        for (const auto& [index, block] : edits->second)
            if (index >= 0 && index < CHUNK_VOLUME && block < BLOCK_COUNT) chunk->blocks[index] = block;
    slot = std::move(chunk);
}

void World::generateChunk(int cx, int cz) {
    auto chunk = std::make_unique<Chunk>();
    chunk->cx = cx;
    chunk->cz = cz;
    terrain_.fill(*chunk);
    insertChunk(std::move(chunk));
}

void World::unloadFar(int pcx, int pcz, int keepRadius) {
    for (auto it = chunks_.begin(); it != chunks_.end();) {
        const Chunk& c = *it->second;
        if (std::max(std::abs(c.cx - pcx), std::abs(c.cz - pcz)) > keepRadius) {
            unloaded_.push_back(it->first);
            it = chunks_.erase(it);
        } else {
            ++it;
        }
    }
}

std::vector<int64_t> World::takeUnloaded() {
    std::vector<int64_t> out;
    out.swap(unloaded_);
    return out;
}

int World::findSpawnY(int x, int z) const {
    for (int y = terrain_.height(x, z) + 1; y < CHUNK_HEIGHT - 2; ++y)
        if (!blockSolid(getBlock(x, y, z)) && !blockSolid(getBlock(x, y + 1, z))) return y;
    return CHUNK_HEIGHT - 2;
}
