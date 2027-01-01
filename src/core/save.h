#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "math.h"
#include "world.h"

// Estado persistido: posição do jogador e blocos alterados. O terreno é regenerado da seed.
struct SaveData {
    uint32_t seed = 0;
    uint16_t worldGenVersion = kWorldGenVersion;
    Vec3 pos;
    float yaw = 0, pitch = 0;
    uint8_t slot = 0;
    WorldEdits edits;
};

enum class LoadResult {
    Ok,
    Missing,       // não há arquivo: mundo novo
    Corrupt,       // nem o arquivo nem o backup servem; os inválidos foram renomeados para .bad
    NewerVersion,  // formato mais novo que este programa: não sobrescrever
    IoError        // existe mas não pôde ser lido: não sobrescrever
};

// Formato binário little-endian, descrito em save.cpp.
std::vector<uint8_t> encodeSave(const SaveData& data);
// Valida tudo (CRC, limites, índices, blocos, posição finita) antes de tocar em `out`.
// Retorna Ok, Corrupt ou NewerVersion.
LoadResult decodeSave(const std::vector<uint8_t>& bytes, SaveData& out);

// Escrita atômica: path.tmp + fsync, anterior vira path.bak, rename para path.
// Em erro loga, mantém o arquivo anterior e retorna false.
bool writeSave(const std::string& path, const SaveData& data);
// Lê path; se estiver ausente ou inválido, tenta path.bak.
LoadResult readSave(const std::string& path, SaveData& out);
