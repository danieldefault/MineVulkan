// World: armazenamento, edições do jogador e marcação de malha suja.
#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>

#include "core/world.h"
#include "test_util.h"

namespace {

// Chunk só de ar: isola o World do gerador de terreno.
void insertEmpty(World& w, int cx, int cz) {
    auto c = std::make_unique<Chunk>();
    c->cx = cx;
    c->cz = cz;
    w.insertChunk(std::move(c));
}

void insertEmptyAround(World& w, int cx, int cz, int r) {
    for (int dz = -r; dz <= r; ++dz)
        for (int dx = -r; dx <= r; ++dx) insertEmpty(w, cx + dx, cz + dz);
}

void clearDirty(World& w) {
    for (const auto& e : w.chunks()) e.second->meshDirty = false;
}

std::vector<int64_t> sorted(std::vector<int64_t> v) {
    std::sort(v.begin(), v.end());
    return v;
}

std::vector<int64_t> dirtyKeys(const World& w) {
    std::vector<int64_t> v;
    for (const auto& e : w.chunks())
        if (e.second->meshDirty) v.push_back(e.first);
    return sorted(v);
}

void testChunkKey() {
    const int coords[] = {0, 1, -1, 7, -12, 62500, -62500, INT32_MAX, INT32_MIN};
    std::vector<int64_t> keys;
    for (int cx : coords)
        for (int cz : coords) {
            const int64_t k = chunkKey(cx, cz);
            CHECK(chunkKeyX(k) == cx && chunkKeyZ(k) == cz);
            keys.push_back(k);
        }
    keys = sorted(keys);
    CHECK(std::adjacent_find(keys.begin(), keys.end()) == keys.end());
}

void testMissingChunk() {
    World w(11);
    insertEmpty(w, -2, 3);  // x -32..-17, z 48..63
    CHECK(w.getChunk(-2, 3) && !w.getChunk(3, -2));
    CHECK(!w.isSolidForPhysics(-17, 60, 48));
    // Chunk ausente: ar para getBlock, sólido para a física, não editável.
    CHECK(w.getBlock(-16, 60, 48) == BLOCK_AIR);
    CHECK(w.isSolidForPhysics(-16, 60, 48));
    CHECK(!w.setBlock(-16, 60, 48, BLOCK_STONE) && !w.breakBlock(-16, 60, 48));
    // Fora da altura do mundo: chão abaixo, céu aberto acima (mesmo sem chunk).
    CHECK(w.isSolidForPhysics(-17, -1, 48) && !w.isSolidForPhysics(-17, CHUNK_HEIGHT, 48));
    CHECK(!w.isSolidForPhysics(-16, CHUNK_HEIGHT, 48));
    CHECK(w.getBlock(-17, -1, 48) == BLOCK_AIR && w.getBlock(-17, CHUNK_HEIGHT, 48) == BLOCK_AIR);
    CHECK(!w.setBlock(-17, -1, 48, BLOCK_STONE) && !w.setBlock(-17, CHUNK_HEIGHT, 48, BLOCK_STONE));
    CHECK(w.edits().empty() && w.editRevision() == 0);
    // Água não segura o jogador.
    w.setBlock(-17, 60, 48, BLOCK_WATER);
    w.setBlock(-18, 60, 48, BLOCK_STONE);
    CHECK(!w.isSolidForPhysics(-17, 60, 48) && w.isSolidForPhysics(-18, 60, 48));
}

void testSetBlockRecordsEdit() {
    World w(11);
    insertEmpty(w, -1, 2);
    CHECK(w.setBlock(-13, 70, 43, BLOCK_PLANKS));  // local (3, 11)
    CHECK(w.getBlock(-13, 70, 43) == BLOCK_PLANKS);
    CHECK(w.getChunk(-1, 2)->get(3, 70, 11) == BLOCK_PLANKS);
    const WorldEdits expected = {{chunkKey(-1, 2), {{Chunk::index(3, 70, 11), BLOCK_PLANKS}}}};
    CHECK(w.edits() == expected);
    const uint64_t rev = w.editRevision();
    CHECK(rev != 0);

    // Bloco igual ao atual: sucesso, sem edição, revisão nem malha nova.
    clearDirty(w);
    CHECK(w.setBlock(-13, 70, 43, BLOCK_PLANKS));
    CHECK(w.setBlock(-12, 70, 43, BLOCK_AIR));
    CHECK(w.edits() == expected && w.editRevision() == rev);
    CHECK(dirtyKeys(w).empty());

    CHECK(w.setBlock(-13, 70, 43, BLOCK_AIR));
    CHECK(w.editRevision() != rev);
    const WorldEdits removed = {{chunkKey(-1, 2), {{Chunk::index(3, 70, 11), BLOCK_AIR}}}};
    CHECK(w.edits() == removed);
}

// Uma edição suja exatamente os chunks que enxergam o bloco (faces e AO).
void testDirtyNeighbors() {
    const int cx = -3, cz = 2;
    World w(11);
    insertEmptyAround(w, cx, cz, 2);
    const int locals[] = {0, 1, 6, 14, 15};
    for (int lz : locals)
        for (int lx : locals) {
            clearDirty(w);
            CHECK(w.setBlock(cx * CHUNK_SIZE + lx, 50, cz * CHUNK_SIZE + lz, BLOCK_STONE));
            std::vector<int64_t> expected;
            for (int dz = -1; dz <= 1; ++dz)
                for (int dx = -1; dx <= 1; ++dx) {
                    const bool seesX = dx == 0 || lx == (dx < 0 ? 0 : 15);
                    const bool seesZ = dz == 0 || lz == (dz < 0 ? 0 : 15);
                    if (seesX && seesZ) expected.push_back(chunkKey(cx + dx, cz + dz));
                }
            CHECK(dirtyKeys(w) == sorted(expected));
        }
}

void testInsertChunk() {
    World w(11);
    insertEmptyAround(w, -4, 1, 1);
    CHECK(w.hasAllNeighbors(-4, 1));
    CHECK(!w.hasAllNeighbors(-3, 1) && !w.hasAllNeighbors(-4, 2));
    CHECK(w.getChunk(-4, 1)->meshDirty);

    // Chunk novo nasce sujo, mas não refaz a malha de quem já estava lá.
    clearDirty(w);
    insertEmpty(w, -2, 1);
    CHECK(dirtyKeys(w) == std::vector<int64_t>{chunkKey(-2, 1)});

    // Posição ocupada: mantém o existente.
    const Chunk* before = w.getChunk(-4, 1);
    auto dup = std::make_unique<Chunk>();
    dup->cx = -4;
    dup->cz = 1;
    dup->set(2, 60, 9, BLOCK_STONE);
    w.insertChunk(std::move(dup));
    CHECK(w.getChunk(-4, 1) == before && w.getChunk(-4, 1)->get(2, 60, 9) == BLOCK_AIR);
    CHECK(w.chunks().size() == 10);

    // generateChunk = fill + insert.
    w.generateChunk(-7, 5);
    auto pure = std::make_unique<Chunk>();
    pure->cx = -7;
    pure->cz = 5;
    w.terrain().fill(*pure);
    const Chunk* gen = w.getChunk(-7, 5);
    CHECK(gen && gen->cx == -7 && gen->cz == 5);
    CHECK(gen && std::memcmp(gen->blocks, pure->blocks, CHUNK_VOLUME) == 0);
}

void testEditsSurviveUnload() {
    struct Edit { int x, y, z; uint8_t b; };
    World w(5);
    for (int cz = -2; cz <= 1; ++cz)
        for (int cx = -2; cx <= 1; ++cx) w.generateChunk(cx, cz);
    const int h = w.terrain().height(3, 11), hn = w.terrain().height(-29, -6);
    const Edit edits[] = {
        {3, h, 11, BLOCK_AIR},        {3, 120, 11, BLOCK_PLANKS},  // chunk (0, 0)
        {-29, hn, -6, BLOCK_AIR},     {-29, 121, -6, BLOCK_COBBLE},  // chunk (-2, -1)
    };
    for (const Edit& e : edits) CHECK(w.getBlock(e.x, e.y, e.z) != e.b && w.setBlock(e.x, e.y, e.z, e.b));
    std::vector<uint8_t> copies[2];
    const int chunks[2][2] = {{0, 0}, {-2, -1}};
    for (int i = 0; i < 2; ++i) {
        const Chunk* c = w.getChunk(chunks[i][0], chunks[i][1]);
        copies[i].assign(c->blocks, c->blocks + CHUNK_VOLUME);
    }

    w.unloadFar(100, 100, 2);
    CHECK(w.chunks().empty());
    const uint64_t rev = w.editRevision();
    for (const auto& c : chunks) w.generateChunk(c[0], c[1]);
    for (const Edit& e : edits) CHECK(w.getBlock(e.x, e.y, e.z) == e.b);
    // O chunk inteiro volta idêntico: nenhuma edição em lugar errado.
    for (int i = 0; i < 2; ++i)
        CHECK(std::memcmp(w.getChunk(chunks[i][0], chunks[i][1])->blocks, copies[i].data(), CHUNK_VOLUME) == 0);
    CHECK(w.editRevision() == rev);  // reaplicar não é editar

    // Mesmo resultado em outro World com as edições restauradas (caminho do save).
    World loaded(5);
    loaded.restoreEdits(w.edits());
    for (int i = 0; i < 2; ++i) {
        loaded.generateChunk(chunks[i][0], chunks[i][1]);
        CHECK(std::memcmp(loaded.getChunk(chunks[i][0], chunks[i][1])->blocks, copies[i].data(), CHUNK_VOLUME) == 0);
    }
    CHECK(loaded.editRevision() == 0);
}

// Edições fora do chunk ou com bloco inexistente são ignoradas; as válidas continuam valendo.
void testInvalidEdits() {
    World w(11);
    const int good = Chunk::index(4, 90, 13);
    w.restoreEdits({{chunkKey(-1, 6),
                     {{-1, BLOCK_STONE},
                      {CHUNK_VOLUME, BLOCK_STONE},
                      {65535, BLOCK_STONE},
                      {Chunk::index(5, 90, 13), BLOCK_COUNT},
                      {CHUNK_VOLUME - 1, BLOCK_SAND},
                      {good, BLOCK_LOG}}}});
    insertEmpty(w, -1, 6);
    const Chunk* c = w.getChunk(-1, 6);
    CHECK(c->cx == -1 && c->cz == 6 && c->meshTicket == 0);  // nada escrito antes de blocks[]
    CHECK(c->blocks[good] == BLOCK_LOG && c->blocks[CHUNK_VOLUME - 1] == BLOCK_SAND);
    CHECK(std::count(c->blocks, c->blocks + CHUNK_VOLUME, BLOCK_AIR) == CHUNK_VOLUME - 2);
}

void testUnloadFar() {
    World w(11);
    insertEmptyAround(w, -5, 3, 3);
    CHECK(w.takeUnloaded().empty());
    w.unloadFar(-4, 3, 2);  // sobram cx -6..-2 e cz 1..5
    std::vector<int64_t> expected;
    for (int cz = 0; cz <= 6; ++cz)
        for (int cx = -8; cx <= -2; ++cx) {
            const bool keep = cx >= -6 && cz >= 1 && cz <= 5;
            CHECK((w.getChunk(cx, cz) != nullptr) == keep);
            if (!keep) expected.push_back(chunkKey(cx, cz));
        }
    CHECK(w.chunks().size() == 25);
    CHECK(sorted(w.takeUnloaded()) == sorted(expected));
    CHECK(w.takeUnloaded().empty());
    w.unloadFar(-4, 3, 2);  // nada novo
    CHECK(w.takeUnloaded().empty());
}

void testBreakBlockWater() {
    World w(11);
    insertEmptyAround(w, -1, 0, 1);
    // Cada face encostada em água enche o buraco, inclusive do outro lado da borda do chunk.
    const int x = -16, y = 40, z = 5;
    const int sides[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, 1, 0}, {0, -1, 0}};
    for (const auto& s : sides) {
        w.setBlock(x, y, z, BLOCK_STONE);
        w.setBlock(x + s[0], y + s[1], z + s[2], BLOCK_WATER);
        CHECK(w.breakBlock(x, y, z));
        CHECK(w.getBlock(x, y, z) == BLOCK_WATER);
        w.setBlock(x + s[0], y + s[1], z + s[2], BLOCK_AIR);
    }
    // Sem água encostada (só na diagonal) fica ar.
    w.setBlock(x, y, z, BLOCK_STONE);
    w.setBlock(x + 1, y + 1, z, BLOCK_WATER);
    CHECK(w.breakBlock(x, y, z) && w.getBlock(x, y, z) == BLOCK_AIR);

    // Píer 3x3 rente ao mar: o furo no centro volta a ser água. Uma camada acima, não:
    // a água não sobe além do nível do mar.
    const int px = -9, pz = 7;
    for (int dz = -2; dz <= 2; ++dz)
        for (int dx = -2; dx <= 2; ++dx) {
            const bool pier = dx >= -1 && dx <= 1 && dz >= -1 && dz <= 1;
            w.setBlock(px + dx, SEA_LEVEL - 1, pz + dz, BLOCK_WATER);
            w.setBlock(px + dx, SEA_LEVEL, pz + dz, pier ? BLOCK_PLANKS : BLOCK_WATER);
        }
    w.setBlock(px, SEA_LEVEL + 1, pz, BLOCK_PLANKS);
    CHECK(w.breakBlock(px, SEA_LEVEL, pz) && w.getBlock(px, SEA_LEVEL, pz) == BLOCK_WATER);
    CHECK(w.breakBlock(px, SEA_LEVEL + 1, pz) && w.getBlock(px, SEA_LEVEL + 1, pz) == BLOCK_AIR);
}

void testFindSpawnY() {
    World w(42);
    const int x = -6, z = 21;  // chunk (-1, 1)
    insertEmpty(w, -1, 1);
    const int h = w.terrain().height(x, z);
    CHECK(w.findSpawnY(x, z) == h + 1);
    // Pula blocos sólidos e vãos de 1 bloco, onde o jogador não cabe.
    w.setBlock(x, h + 1, z, BLOCK_LOG);
    w.setBlock(x, h + 3, z, BLOCK_LEAVES);
    CHECK(w.findSpawnY(x, z) == h + 4);
    w.setBlock(x, h + 4, z, BLOCK_WATER);  // água não ocupa o espaço
    CHECK(w.findSpawnY(x, z) == h + 4);
    for (int y = h + 1; y < CHUNK_HEIGHT; ++y) w.setBlock(x, y, z, BLOCK_STONE);
    CHECK(w.findSpawnY(x, z) == CHUNK_HEIGHT - 2);
}

}  // namespace

void runWorldTests() {
    testChunkKey();
    testMissingChunk();
    testSetBlockRecordsEdit();
    testDirtyNeighbors();
    testInsertChunk();
    testEditsSurviveUnload();
    testInvalidEdits();
    testUnloadFar();
    testBreakBlockWater();
    testFindSpawnY();
}
