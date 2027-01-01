#include "terrain.h"

#include <algorithm>
#include <cstdlib>

namespace {
constexpr int kMountainHeight = 86;  // acima disto: montanha (pedra exposta)
constexpr int kSnowLine = 98;        // acima disto: neve em qualquer bioma
constexpr int kCliffDrop = 3;        // desnível p/ algum vizinho a partir do qual a encosta é pedra
}  // namespace

TerrainGenerator::TerrainGenerator(uint32_t seed)
    : seed_(seed),
      continental_(seed * 31u + 1u),
      hills_(seed * 31u + 2u),
      mountains_(seed * 31u + 3u),
      temperature_(seed * 31u + 4u),
      humidity_(seed * 31u + 5u) {}

const char* biomeName(Biome b) {
    switch (b) {
        case Biome::Plains: return "planicie";
        case Biome::Forest: return "floresta";
        case Biome::Desert: return "deserto";
        case Biome::Tundra: return "tundra";
        case Biome::Mountains: return "montanha";
        case Biome::Ocean: return "oceano";
    }
    return "?";
}

int TerrainGenerator::height(int x, int z) const {
    float fx = static_cast<float>(x), fz = static_cast<float>(z);
    float c = continental_.fbm(fx * 0.0025f, fz * 0.0025f, 4);
    float h = hills_.fbm(fx * 0.012f, fz * 0.012f, 4);
    // O fBm fica quase sempre em [-0.2, 0.2]: começa a subir a partir do percentil ~67
    // (0.05) para que ~5% das colunas passem de kMountainHeight.
    float m = std::max(0.0f, (mountains_.fbm(fx * 0.005f, fz * 0.005f, 4) - 0.05f) / 0.16f);
    // Oceanos onde o continental é baixo (~28% abaixo de -0.07): afunda até 20 blocos
    // com transição suave (smoothstep), formando costas em vez de degraus.
    float o = std::clamp((-0.07f - c) / 0.08f, 0.0f, 1.0f);
    float y = 46.0f + c * 12.0f + h * 7.0f + m * m * 55.0f - o * o * (3.0f - 2.0f * o) * 20.0f;
    // Comprime suavemente acima de 90 rumo ao teto (assíntota): picos continuam pontudos
    // em vez de virarem platôs cortados em CHUNK_HEIGHT - 12. Só com + - * / (sem exp): a libm
    // muda entre plataformas, e a altura precisa ser idêntica em todas.
    const float knee = 90.0f, room = static_cast<float>(CHUNK_HEIGHT - 12) - knee;
    if (y > knee) y = knee + room * (y - knee) / (room + y - knee);
    return std::clamp(static_cast<int>(y), 4, CHUNK_HEIGHT - 12);
}

Biome TerrainGenerator::biomeAt(int x, int z, int height) const {
    if (height > kMountainHeight) return Biome::Mountains;
    if (height < SEA_LEVEL - 2) return Biome::Ocean;
    float fx = static_cast<float>(x) * 0.0016f, fz = static_cast<float>(z) * 0.0016f;
    // Limiares escolhidos pelos percentis do fBm (~[-0.16, 0.16] em 80% das colunas). No mundo:
    // ~28% floresta, ~19% planície, ~19% oceano, ~16% tundra, ~13% deserto, ~5% montanha.
    float t = temperature_.fbm(fx, fz, 3);
    if (t < -0.10f) return Biome::Tundra;
    float h = humidity_.fbm(fx + 100.0f, fz, 3);
    if (t > 0.07f && h < 0.03f) return Biome::Desert;
    return h > 0.0f ? Biome::Forest : Biome::Plains;
}

void TerrainGenerator::fill(Chunk& c) const {
    const int x0 = c.cx * CHUNK_SIZE, z0 = c.cz * CHUNK_SIZE;
    // Alturas com borda de 1 coluna: o desnível para os vizinhos define os penhascos.
    constexpr int HP = CHUNK_SIZE + 2;
    int heights[HP * HP];
    for (int z = 0; z < HP; ++z)
        for (int x = 0; x < HP; ++x)
            heights[z * HP + x] = height(x0 + x - 1, z0 + z - 1);
    for (int lz = 0; lz < CHUNK_SIZE; ++lz) {
        for (int lx = 0; lx < CHUNK_SIZE; ++lx) {
            int wx = x0 + lx, wz = z0 + lz;
            const int* hp = &heights[(lz + 1) * HP + lx + 1];
            int h = *hp;
            int lowest = std::min(std::min(hp[-1], hp[1]), std::min(hp[-HP], hp[HP]));
            bool cliff = h - lowest >= kCliffDrop;
            Biome biome = biomeAt(wx, wz, h);
            uint8_t top = BLOCK_GRASS, sub = BLOCK_DIRT, deep = BLOCK_STONE;
            switch (biome) {
                case Biome::Desert: top = sub = BLOCK_SAND; deep = BLOCK_SANDSTONE; break;
                case Biome::Tundra: top = BLOCK_SNOW; break;
                case Biome::Mountains: top = h > kSnowLine ? BLOCK_SNOW_BLOCK : BLOCK_STONE; sub = BLOCK_STONE; break;
                default: break;
            }
            if (h < SEA_LEVEL) {
                top = sub = BLOCK_SAND;  // fundo do mar/lago
            } else if (h <= SEA_LEVEL + 1 && biome != Biome::Tundra && biome != Biome::Mountains) {
                top = sub = BLOCK_SAND;  // praia
            }
            // Encosta íngreme: rocha exposta (sem degraus de grama/terra), exceto no deserto.
            if (cliff && biome != Biome::Desert) top = sub = BLOCK_STONE;
            // O chunk chega zerado: acima do terreno e da água já é ar.
            for (int y = 0; y <= std::max(h, SEA_LEVEL); ++y) {
                uint8_t b;
                if (y == 0) b = BLOCK_BEDROCK;
                else if (y < h - 8) b = BLOCK_STONE;
                else if (y < h - 4) b = deep;  // arenito sob a areia do deserto
                else if (y < h) b = sub;
                else if (y == h) b = top;
                else b = BLOCK_WATER;
                c.set(lx, y, lz, b);
            }
        }
    }
    placeVegetation(c);
}

// Vegetação é função pura da coluna: cada chunk insere as partes que caem dentro dele,
// inclusive copas de árvores com tronco no chunk vizinho. Não há escrita entre chunks.
void TerrainGenerator::placeVegetation(Chunk& c) const {
    const int x0 = c.cx * CHUNK_SIZE, z0 = c.cz * CHUNK_SIZE;
    auto put = [&](int wx, int y, int wz, uint8_t b, bool onlyAir) {
        int lx = wx - x0, lz = wz - z0;
        if (lx < 0 || lx >= CHUNK_SIZE || lz < 0 || lz >= CHUNK_SIZE || y < 0 || y >= CHUNK_HEIGHT) return;
        if (onlyAir && c.get(lx, y, lz) != BLOCK_AIR) return;
        c.set(lx, y, lz, b);
    };
    // Copa redonda (carvalho): 2 camadas de raio 2 + 2 de raio 1, cantos aleatórios.
    auto oak = [&](int tx, int tz, int ground, uint32_t h) {
        int top = ground + 4 + static_cast<int>((h >> 8) % 3u);
        for (int y = top - 2; y <= top + 1; ++y) {
            int r = (y >= top) ? 1 : 2;
            for (int dz = -r; dz <= r; ++dz)
                for (int dx = -r; dx <= r; ++dx) {
                    bool corner = (std::abs(dx) == r && std::abs(dz) == r);
                    if (corner && (r == 1 || (hash2i(tx * 5 + dx, tz * 5 + dz + y, seed_ ^ 0x5bd1e995u) & 1u)))
                        continue;
                    put(tx + dx, y, tz + dz, BLOCK_LEAVES, true);
                }
        }
        for (int y = ground + 1; y <= top; ++y) put(tx, y, tz, BLOCK_LOG, false);
    };
    // Pinheiro: tronco alto e copa cônica alternando raios 2/1, ponta no topo.
    auto spruce = [&](int tx, int tz, int ground, uint32_t h) {
        int top = ground + 6 + static_cast<int>((h >> 8) % 3u);
        put(tx, top + 1, tz, BLOCK_SPRUCE_LEAVES, true);
        for (int y = ground + 3; y <= top; ++y) {
            int r = (y >= top - 1) ? 1 : ((top - y) % 2 == 0 ? 2 : 1);
            for (int dz = -r; dz <= r; ++dz)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::abs(dx) == r && std::abs(dz) == r) continue;  // sem cantos
                    put(tx + dx, y, tz + dz, BLOCK_SPRUCE_LEAVES, true);
                }
        }
        for (int y = ground + 1; y <= top; ++y) put(tx, y, tz, BLOCK_LOG, false);
    };
    for (int tz = z0 - 2; tz < z0 + CHUNK_SIZE + 2; ++tz) {
        for (int tx = x0 - 2; tx < x0 + CHUNK_SIZE + 2; ++tx) {
            uint32_t h = hash2i(tx, tz, seed_);
            if (h % 41u != 0) continue;  // filtro barato antes de calcular altura/bioma
            int ground = height(tx, tz);
            int lowest = std::min(std::min(height(tx - 1, tz), height(tx + 1, tz)),
                                  std::min(height(tx, tz - 1), height(tx, tz + 1)));
            if (ground - lowest >= kCliffDrop) continue;  // nada cresce em rocha exposta
            if (ground <= SEA_LEVEL + 1) continue;          // nem na água ou na praia
            uint32_t roll = (h >> 16) % 16u;  // densidade por bioma: chance = n/16 dos candidatos
            switch (biomeAt(tx, tz, ground)) {
                case Biome::Forest:
                    if (roll < 12) oak(tx, tz, ground, h);
                    break;
                case Biome::Plains:
                    if (roll < 2) oak(tx, tz, ground, h);
                    break;
                case Biome::Tundra:
                    if (roll < 6) spruce(tx, tz, ground, h);
                    break;
                case Biome::Desert:
                    if (roll < 3)  // cacto de 1 a 3 blocos
                        for (int y = ground + 1; y <= ground + 1 + static_cast<int>((h >> 8) % 3u); ++y)
                            put(tx, y, tz, BLOCK_CACTUS, true);
                    break;
                case Biome::Mountains:
                case Biome::Ocean: break;
            }
        }
    }
}

bool TerrainGenerator::findLand(int& x, int& z, int maxRadius) const {
    for (int r = 0; r <= maxRadius; r += 4)
        for (int dz = -r; dz <= r; dz += 4)
            for (int dx = -r; dx <= r; dx += 4) {
                if (std::max(std::abs(dx), std::abs(dz)) != r) continue;
                if (height(x + dx, z + dz) > SEA_LEVEL + 1) {
                    x += dx;
                    z += dz;
                    return true;
                }
            }
    return false;
}
