// TerrainGenerator: determinismo, camadas, biomas, vegetação e findLand.
#include <algorithm>
#include <cinttypes>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <unordered_map>

#include "core/terrain.h"
#include "test_util.h"

namespace {
constexpr Biome kAllBiomes[] = {Biome::Plains, Biome::Forest,    Biome::Desert,
                                Biome::Tundra, Biome::Mountains, Biome::Ocean};
constexpr int kBiomeCount = 6;

std::unique_ptr<Chunk> makeChunk(const TerrainGenerator& gen, int cx, int cz) {
    auto c = std::make_unique<Chunk>();
    c->cx = cx;
    c->cz = cz;
    gen.fill(*c);
    return c;
}

// Leitura por coordenada global, gerando cada chunk na primeira consulta.
struct Blocks {
    const TerrainGenerator& gen;
    std::unordered_map<int64_t, std::unique_ptr<Chunk>> chunks;

    uint8_t get(int x, int y, int z) {
        const int cx = floorDiv(x, CHUNK_SIZE), cz = floorDiv(z, CHUNK_SIZE);
        auto& c = chunks[chunkKey(cx, cz)];
        if (!c) c = makeChunk(gen, cx, cz);
        return c->get(x - cx * CHUNK_SIZE, y, z - cz * CHUNK_SIZE);
    }
};

// Coluna mais próxima da origem que satisfaz pred(x, z) (varredura em grade de 8).
template <class Pred>
bool findColumn(Pred pred, int& ox, int& oz) {
    for (int r = 0; r < 2000; r += 8)
        for (int z = -r; z <= r; z += 8)
            for (int x = -r; x <= r; x += std::abs(z) == r ? 8 : 2 * r)  // só a borda do anel
                if (pred(x, z)) {
                    ox = x;
                    oz = z;
                    return true;
                }
    return false;
}

bool findBiome(const TerrainGenerator& gen, Biome b, int& ox, int& oz) {
    return findColumn([&](int x, int z) { return gen.biomeAt(x, z) == b; }, ox, oz);
}

// Encosta: 3 blocos ou mais acima de algum vizinho.
bool isCliff(const TerrainGenerator& gen, int x, int z) {
    return gen.height(x, z) - std::min({gen.height(x - 1, z), gen.height(x + 1, z), gen.height(x, z - 1),
                                        gen.height(x, z + 1)}) >= 3;
}

void testSeeds() {
    const TerrainGenerator a(1234), b(1234), c(999);
    bool differs = false;
    for (int i = -40; i < 40; ++i) {
        const int x = i * 13 + 5, z = i * -37 + 11;
        CHECK(a.height(x, z) == b.height(x, z));
        CHECK(a.biomeAt(x, z) == b.biomeAt(x, z));
        differs |= a.height(x, z) != c.height(x, z);
    }
    CHECK(differs);
    CHECK(a.seed() == 1234);
}

// Ids gravados no save: renumerar trocaria os blocos dos mundos existentes.
void testBlockIds() {
    const uint8_t ids[] = {BLOCK_AIR,       BLOCK_GRASS,  BLOCK_DIRT,          BLOCK_STONE,
                           BLOCK_SAND,      BLOCK_LOG,    BLOCK_LEAVES,        BLOCK_PLANKS,
                           BLOCK_COBBLE,    BLOCK_BEDROCK, BLOCK_SNOW,         BLOCK_SNOW_BLOCK,
                           BLOCK_SANDSTONE, BLOCK_CACTUS, BLOCK_SPRUCE_LEAVES, BLOCK_WATER};
    for (size_t i = 0; i < sizeof(ids); ++i) CHECK(ids[i] == i);
}

// O save guarda só as edições: se o terreno de uma seed muda, as construções ficam sobre outro
// relevo. Estes hashes não dependem de compilador nem de flags (exige -ffp-contract=off).
void testFixedHashes() {
    const struct { uint32_t seed; int cx, cz; uint64_t hash; } expected[] = {
        {1337u, -7, -10, 0x04d9d457e7455109u},  // planície
        {1337u, 1, -1, 0xf10859272303d0c0u},  // floresta
        {1337u, -1, -2, 0x6d668c30c5b69970u},  // deserto
        {1337u, -3, -15, 0x24ae82c3e788e130u},  // tundra
        {1337u, -17, -5, 0x4a4747c9b79672dcu},  // montanha
        {1337u, 7, -8, 0x041d8c285b915389u},  // oceano
        {0u, -500, 777, 0xb2729182b2f24579u},  // longe da origem
        {4294967295u, 3001, -2048, 0x49b22ff542022264u},  // seed máxima
    };
    for (const auto& e : expected) {
        const auto c = makeChunk(TerrainGenerator(e.seed), e.cx, e.cz);
        uint64_t h = 0xcbf29ce484222325u;  // FNV-1a
        for (uint8_t b : c->blocks) h = (h ^ b) * 0x100000001b3u;
        if (h == e.hash) continue;
        std::printf("FALHOU: a seed %u gera outro terreno no chunk (%d, %d): 0x%016" PRIx64 ", era 0x%016" PRIx64
                    ".\n  Se a mudança é intencional, INCREMENTE kWorldGenVersion (terrain.h) e atualize o hash.\n",
                    e.seed, e.cx, e.cz, h, e.hash);
        ++g_failed;
    }
}

// Cada chunk é função pura da posição: nem a ordem nem a instância influem.
void testOrderIndependent() {
    const TerrainGenerator a(77), b(77);
    std::unordered_map<int64_t, std::unique_ptr<Chunk>> forward;
    for (int cz = -6; cz <= 3; ++cz)
        for (int cx = -2; cx <= 5; ++cx) forward[chunkKey(cx, cz)] = makeChunk(a, cx, cz);
    for (int cx = 5; cx >= -2; --cx)
        for (int cz = 3; cz >= -6; --cz) {
            const auto c = makeChunk(b, cx, cz);
            CHECK(std::memcmp(c->blocks, forward[chunkKey(cx, cz)]->blocks, CHUNK_VOLUME) == 0);
        }
}

// Camadas de cada coluna em torno de um ponto de cada bioma e de um penhasco na floresta.
void testColumns() {
    const TerrainGenerator gen(1337);
    int centers[kBiomeCount + 1][2] = {};
    for (int i = 0; i < kBiomeCount; ++i) CHECK(findBiome(gen, kAllBiomes[i], centers[i][0], centers[i][1]));
    const auto forestCliff = [&](int x, int z) { return isCliff(gen, x, z) && gen.biomeAt(x, z) == Biome::Forest; };
    CHECK(findColumn(forestCliff, centers[kBiomeCount][0], centers[kBiomeCount][1]));
    for (const auto& center : centers) {
        Blocks w{gen, {}};
        for (int z = center[1] - 24; z < center[1] + 24; ++z)
            for (int x = center[0] - 24; x < center[0] + 24; ++x) {
                const int h = gen.height(x, z);
                const Biome biome = gen.biomeAt(x, z);
                CHECK(h >= 4 && h <= CHUNK_HEIGHT - 12);
                CHECK(w.get(x, 0, z) == BLOCK_BEDROCK);
                bool ground = true;
                for (int y = 1; y <= h; ++y) ground &= blockSolid(w.get(x, y, z)) && w.get(x, y, z) != BLOCK_BEDROCK;
                CHECK(ground);
                bool water = true;
                for (int y = h + 1; y <= SEA_LEVEL; ++y) water &= w.get(x, y, z) == BLOCK_WATER;
                CHECK(water);
                CHECK(w.get(x, std::max(h, SEA_LEVEL) + 1, z) != BLOCK_WATER);
                CHECK(w.get(x, CHUNK_HEIGHT - 1, z) == BLOCK_AIR);

                const uint8_t top = w.get(x, h, z), deep = w.get(x, h - 6, z);
                uint8_t expected = BLOCK_GRASS;
                if (biome == Biome::Desert) expected = BLOCK_SAND;
                else if (isCliff(gen, x, z)) expected = BLOCK_STONE;
                else if (biome == Biome::Mountains) expected = h > 98 ? BLOCK_SNOW_BLOCK : BLOCK_STONE;
                else if (h < SEA_LEVEL) expected = BLOCK_SAND;
                else if (biome == Biome::Tundra) expected = BLOCK_SNOW;
                else if (h <= SEA_LEVEL + 1) expected = BLOCK_SAND;  // praia
                CHECK(top == expected);
                CHECK(deep == (biome == Biome::Desert ? BLOCK_SANDSTONE : BLOCK_STONE));
            }
    }
}

// Proporções globais, e a mesma variedade na origem: sem deslocar as oitavas do fBm, a origem
// cai num zero comum a todas e é sempre planície ou floresta, em qualquer seed.
void testBiomeDistribution() {
    constexpr int kSeeds = 400, kSide = 10;
    int world[kBiomeCount] = {}, origin[kBiomeCount] = {};
    for (uint32_t seed = 0; seed < kSeeds; ++seed) {
        const TerrainGenerator gen(seed);
        ++origin[static_cast<int>(gen.biomeAt(8, 8))];
        for (int i = 0; i < kSide * kSide; ++i)
            ++world[static_cast<int>(gen.biomeAt((i % kSide - 5) * 613, (i / kSide - 5) * 587))];
    }
    const struct { Biome biome; double min, max; } ranges[] = {
        {Biome::Plains, 0.14, 0.25}, {Biome::Forest, 0.22, 0.34},    {Biome::Desert, 0.08, 0.18},
        {Biome::Tundra, 0.11, 0.21}, {Biome::Mountains, 0.02, 0.08}, {Biome::Ocean, 0.14, 0.25},
    };
    for (const auto& r : ranges) {
        const int i = static_cast<int>(r.biome);
        const double share = world[i] / static_cast<double>(kSeeds * kSide * kSide);
        CHECK(share > r.min && share < r.max);
        CHECK(origin[i] / static_cast<double>(kSeeds) > r.min / 2);
    }
}

// Vegetação pelo bioma do tronco, com contagens que não passam por vazio.
void testVegetation() {
    const TerrainGenerator gen(1337);
    int columns[kBiomeCount] = {}, oaks[kBiomeCount] = {}, spruces[kBiomeCount] = {}, cacti[kBiomeCount] = {};
    for (Biome wanted : kAllBiomes) {
        int ox = 0, oz = 0;
        if (!findBiome(gen, wanted, ox, oz)) continue;  // ausência já acusada em testColumns
        Blocks w{gen, {}};
        for (int z = oz - 50; z < oz + 50; ++z)
            for (int x = ox - 50; x < ox + 50; ++x) {
                const int h = gen.height(x, z);
                const uint8_t above = w.get(x, h + 1, z);
                const bool barren = h <= SEA_LEVEL + 1 || isCliff(gen, x, z);
                if (barren) {  // água, praia ou rocha exposta
                    CHECK(above != BLOCK_LOG && above != BLOCK_CACTUS);
                    continue;
                }
                const int b = static_cast<int>(gen.biomeAt(x, z));
                ++columns[b];
                cacti[b] += above == BLOCK_CACTUS;
                if (above != BLOCK_LOG) continue;
                int top = h + 1;
                while (w.get(x, top + 1, z) == BLOCK_LOG) ++top;
                CHECK(top - h >= 4 && top - h <= 8);
                // Copa do tipo certo; outra árvore encostada pode ter ocupado a ponta antes.
                const uint8_t tip = w.get(x, top + 1, z);
                CHECK(tip == BLOCK_LEAVES || tip == BLOCK_SPRUCE_LEAVES);
                ++(tip == BLOCK_SPRUCE_LEAVES ? spruces : oaks)[b];
            }
    }
    const int desert = static_cast<int>(Biome::Desert), tundra = static_cast<int>(Biome::Tundra);
    const int forest = static_cast<int>(Biome::Forest), plains = static_cast<int>(Biome::Plains);
    for (int b = 0; b < kBiomeCount; ++b) {
        CHECK((cacti[b] > 0) == (b == desert));
        CHECK((spruces[b] > 0) == (b == tundra));
        CHECK((oaks[b] > 0) == (b == forest || b == plains));
    }
    CHECK(cacti[desert] >= 10);
    CHECK(spruces[tundra] >= 20);
    // Floresta bem mais densa que planície.
    CHECK(oaks[forest] * static_cast<double>(columns[plains]) > 3.0 * oaks[plains] * columns[forest]);
}

// Tronco encostado na borda: a copa continua no chunk vizinho, nos quatro lados.
void testCanopiesCrossBorders() {
    const TerrainGenerator gen(1337);
    for (Biome wanted : {Biome::Forest, Biome::Tundra}) {
        int ox = 0, oz = 0;
        if (!findBiome(gen, wanted, ox, oz)) continue;
        Blocks w{gen, {}};
        const int dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        int crossed[4] = {};
        for (int z = oz - 80; z < oz + 80; ++z)
            for (int x = ox - 80; x < ox + 80; ++x) {
                const int h = gen.height(x, z);
                if (w.get(x, h + 1, z) != BLOCK_LOG) continue;
                int top = h + 1;
                while (w.get(x, top + 1, z) == BLOCK_LOG) ++top;
                for (int d = 0; d < 4; ++d) {
                    const int nx = x + dirs[d][0], nz = z + dirs[d][1];
                    if (floorDiv(nx, CHUNK_SIZE) == floorDiv(x, CHUNK_SIZE) &&
                        floorDiv(nz, CHUNK_SIZE) == floorDiv(z, CHUNK_SIZE)) continue;
                    CHECK(w.get(nx, top, nz) != BLOCK_AIR);
                    ++crossed[d];
                }
            }
        for (int n : crossed) CHECK(n > 0);
    }
}

void testFindLand() {
    const TerrainGenerator gen(1337);
    int ox = 0, oz = 0;
    CHECK(findBiome(gen, Biome::Ocean, ox, oz));
    int x = ox, z = oz;
    CHECK(!gen.findLand(x, z, 0));
    CHECK(x == ox && z == oz);  // sem terra no raio: posição intacta
    CHECK(gen.findLand(x, z, 2048));
    CHECK(gen.height(x, z) > SEA_LEVEL + 1);
    // Nada mais perto na grade de busca.
    const int r = std::max(std::abs(x - ox), std::abs(z - oz));
    CHECK(r > 0);
    for (int dz = 4 - r; dz < r; dz += 4)
        for (int dx = 4 - r; dx < r; dx += 4) CHECK(gen.height(ox + dx, oz + dz) <= SEA_LEVEL + 1);
    // Já em terra firme: não sai do lugar.
    const int lx = x, lz = z;
    CHECK(gen.findLand(x, z, 2048));
    CHECK(x == lx && z == lz);
}
}  // namespace

void runTerrainTests() {
    testSeeds();
    testBlockIds();
    testFixedHashes();
    testOrderIndependent();
    testColumns();
    testBiomeDistribution();
    testVegetation();
    testCanopiesCrossBorders();
    testFindLand();
}
