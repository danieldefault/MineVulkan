#pragma once
#include <cstdint>

#include "chunk.h"
#include "noise.h"

// Incrementar sempre que a mesma seed passar a gerar blocos diferentes: o save guarda só
// as edições do jogador, então depende de o terreno por baixo continuar o mesmo.
constexpr uint16_t kWorldGenVersion = 1;

constexpr int SEA_LEVEL = 44;  // colunas abaixo disto ficam cobertas de água até aqui

enum class Biome : uint8_t { Plains, Forest, Desert, Tundra, Mountains, Ocean };
const char* biomeName(Biome b);

// Função pura da seed: imutável depois de construída, pode ser usada por várias threads.
class TerrainGenerator {
public:
    explicit TerrainGenerator(uint32_t seed);

    uint32_t seed() const { return seed_; }
    int height(int x, int z) const;
    // Bioma da coluna: temperatura e umidade (ruídos de baixa frequência) + altitude.
    Biome biomeAt(int x, int z) const { return biomeAt(x, z, height(x, z)); }
    Biome biomeAt(int x, int z, int height) const;  // evita recalcular a altura
    // Coluna de terra firme (acima do nível do mar) mais próxima de (x, z), em espiral.
    bool findLand(int& x, int& z, int maxRadius) const;

    // Preenche terreno e vegetação de um chunk recém-criado (cx/cz definidos, blocos zerados).
    void fill(Chunk& c) const;

private:
    void placeVegetation(Chunk& c) const;

    uint32_t seed_;
    Noise2D continental_, hills_, mountains_, temperature_, humidity_;
};
