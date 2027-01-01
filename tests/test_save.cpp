#include <dirent.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include "core/save.h"
#include "test_util.h"

namespace {
using Bytes = std::vector<uint8_t>;

// Diretório temporário de um teste, apagado no fim.
struct TempDir {
    std::string dir;
    TempDir() {
        const char* base = std::getenv("TMPDIR");
        dir = std::string(base && *base ? base : "/tmp") + "/vc_save_XXXXXX";
        if (!mkdtemp(&dir[0])) {
            std::perror("mkdtemp");
            std::exit(1);
        }
    }
    ~TempDir() { removeTree(dir); }
    std::string path(const char* name) const { return dir + "/" + name; }

    static void removeTree(const std::string& path) {
        if (DIR* d = opendir(path.c_str())) {
            while (dirent* e = readdir(d)) {
                const std::string name = e->d_name;
                if (name != "." && name != "..") removeTree(path + "/" + name);
            }
            closedir(d);
        }
        std::remove(path.c_str());
    }
};

bool exists(const std::string& path) { return access(path.c_str(), F_OK) == 0; }

Bytes readFile(const std::string& path) {
    Bytes b;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        for (int c; (c = std::fgetc(f)) != EOF;) b.push_back(static_cast<uint8_t>(c));
        std::fclose(f);
    }
    return b;
}

void writeFile(const std::string& path, const Bytes& b) {
    FILE* f = std::fopen(path.c_str(), "wb");
    CHECK(f && std::fwrite(b.data(), 1, b.size(), f) == b.size());
    if (f) std::fclose(f);
}

// Recalcula o CRC do fim, para que a rejeição venha da validação do campo e não do CRC.
Bytes withCrc(Bytes b) {
    uint32_t crc = ~0u;
    for (size_t i = 0; i < b.size() - 4; ++i) {
        crc ^= b[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (crc & 1 ? 0xEDB88320u : 0u);
    }
    for (int i = 0; i < 4; ++i) b[b.size() - 4 + i] = static_cast<uint8_t>(~crc >> (8 * i));
    return b;
}

SaveData sample() {
    SaveData d;
    d.seed = 0xDEADBEEF;
    d.worldGenVersion = 7;
    d.pos = {-35.25f, 61.5f, 1027.75f};
    d.yaw = -1.5f;
    d.pitch = 0.25f;
    d.slot = 3;
    d.edits[chunkKey(2, -5)][5] = BLOCK_WATER;
    d.edits[chunkKey(-3, 64)][CHUNK_VOLUME - 1] = BLOCK_AIR;
    d.edits[chunkKey(-3, 64)][0x1234] = BLOCK_PLANKS;
    return d;
}

// sample() serializado por um programa independente (struct + zlib do Python).
const Bytes kSampleBytes = {
    0x56, 0x43, 0x53, 0x56, 0x01, 0x00, 0x07, 0x00, 0xEF, 0xBE, 0xAD, 0xDE,  // "VCSV", formato, gerador, seed
    0x00, 0x00, 0x0D, 0xC2, 0x00, 0x00, 0x76, 0x42, 0x00, 0x78, 0x80, 0x44,  // x, y, z
    0x00, 0x00, 0xC0, 0xBF, 0x00, 0x00, 0x80, 0x3E,                          // yaw, pitch
    0x03, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,                          // slot + zeros, nChunks
    0xFD, 0xFF, 0xFF, 0xFF, 0x40, 0x00, 0x00, 0x00, 0x02, 0x00,              // chunk (-3, 64), 2 blocos
    0x34, 0x12, 0x07, 0xFF, 0x7F, 0x00,                                      //
    0x02, 0x00, 0x00, 0x00, 0xFB, 0xFF, 0xFF, 0xFF, 0x01, 0x00,              // chunk (2, -5), 1 bloco
    0x05, 0x00, 0x0F,                                                        //
    0x11, 0xC6, 0xA5, 0xDD};                                                 // CRC32
constexpr size_t kOffFormat = 4, kOffX = 12, kOffY = 16, kOffZ = 20, kOffYaw = 24, kOffPitch = 28, kOffSlot = 32,
                 kOffChunkCount = 36, kOffCount0 = 48, kOffIndex0 = 50, kOffBlock0 = 52, kOffIndex1 = 53,
                 kOffChunk1 = 56, kOffCount1 = 64;

bool same(const SaveData& a, const SaveData& b) {
    return a.seed == b.seed && a.worldGenVersion == b.worldGenVersion && a.pos.x == b.pos.x && a.pos.y == b.pos.y &&
           a.pos.z == b.pos.z && a.yaw == b.yaw && a.pitch == b.pitch && a.slot == b.slot && a.edits == b.edits;
}

Bytes patched(size_t offset, const Bytes& value) {
    Bytes b = kSampleBytes;
    for (size_t i = 0; i < value.size(); ++i) b[offset + i] = value[i];
    return withCrc(b);
}
Bytes patchedFloat(size_t offset, float v) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&v);  // os testes só rodam em little-endian
    return patched(offset, Bytes(p, p + 4));
}
Bytes futureSave() { return patched(kOffFormat, {2, 0}); }

// O resultado é o esperado e, se não for Ok, `out` fica intacto.
bool decodesAs(const Bytes& b, LoadResult expected) {
    SaveData d;
    d.seed = 42;
    return decodeSave(b, d) == expected && (expected == LoadResult::Ok || (d.seed == 42 && d.edits.empty()));
}

void testFormat() {
    CHECK(encodeSave(sample()) == kSampleBytes);
    SaveData d;
    d.edits[chunkKey(9, 9)][1] = BLOCK_STONE;  // o que havia em `out` é substituído
    CHECK(decodeSave(kSampleBytes, d) == LoadResult::Ok);
    CHECK(same(d, sample()));

    // Mesmo conteúdo inserido em ordem inversa: mesmos bytes. Chunk sem edições não é gravado.
    SaveData a = sample(), b = sample();
    for (int i = 0; i < 300; ++i) a.edits[chunkKey(i % 50 - 25, 7 - i % 50)][i * 101] = BLOCK_STONE;
    for (int i = 299; i >= 0; --i) b.edits[chunkKey(i % 50 - 25, 7 - i % 50)][i * 101] = BLOCK_STONE;
    b.edits[chunkKey(-1, 400)];
    CHECK(encodeSave(a) == encodeSave(b));
    CHECK(decodeSave(encodeSave(a), d) == LoadResult::Ok && same(d, a));

    // Chunk com todos os blocos alterados: n = 32768 ainda cabe no u16.
    SaveData full;
    for (int i = 0; i < CHUNK_VOLUME; ++i) full.edits[chunkKey(-1, 3)][i] = static_cast<uint8_t>(i % BLOCK_COUNT);
    CHECK(decodeSave(encodeSave(full), d) == LoadResult::Ok && same(d, full));
}

void testDamage() {
    for (size_t size = 0; size < kSampleBytes.size(); ++size) {
        const Bytes cut(kSampleBytes.begin(), kSampleBytes.begin() + static_cast<long>(size));
        CHECK(decodesAs(cut, LoadResult::Corrupt));
        if (size >= 10) CHECK(decodesAs(withCrc(cut), LoadResult::Corrupt));
    }
    for (size_t bit = 0; bit < kSampleBytes.size() * 8; ++bit) {
        Bytes flipped = kSampleBytes;
        flipped[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
        CHECK(decodesAs(flipped, LoadResult::Corrupt));
        // Com CRC válido o arquivo pode até ser aceito, mas nunca com conteúdo fora dos limites.
        SaveData d;
        if (decodeSave(withCrc(flipped), d) != LoadResult::Ok) continue;
        CHECK(std::fabs(d.pos.x) <= 1e6f && std::fabs(d.pos.z) <= 1e6f && d.pos.y >= 0 && d.pos.y <= 256);
        CHECK(std::isfinite(d.yaw) && std::isfinite(d.pitch));
        for (const auto& c : d.edits)
            for (const auto& e : c.second)
                CHECK(e.first >= 0 && e.first < CHUNK_VOLUME && e.second < BLOCK_COUNT);
    }
}

void testValidation() {
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    for (size_t offset : {kOffX, kOffY, kOffZ, kOffYaw, kOffPitch})
        for (float v : {nan, inf, -inf}) CHECK(decodesAs(patchedFloat(offset, v), LoadResult::Corrupt));
    for (size_t offset : {kOffX, kOffZ}) {
        CHECK(decodesAs(patchedFloat(offset, -1e6f), LoadResult::Ok));
        CHECK(decodesAs(patchedFloat(offset, 1000001.0f), LoadResult::Corrupt));
        CHECK(decodesAs(patchedFloat(offset, -1000001.0f), LoadResult::Corrupt));
    }
    CHECK(decodesAs(patchedFloat(kOffY, 0.0f), LoadResult::Ok));
    CHECK(decodesAs(patchedFloat(kOffY, 256.0f), LoadResult::Ok));
    CHECK(decodesAs(patchedFloat(kOffY, -0.5f), LoadResult::Corrupt));
    CHECK(decodesAs(patchedFloat(kOffY, 256.5f), LoadResult::Corrupt));

    CHECK(decodesAs(patched(kOffSlot, {0xFF}), LoadResult::Ok));  // hotbar encurtada não invalida o mundo
    CHECK(decodesAs(patched(kOffSlot + 2, {1}), LoadResult::Corrupt));  // os zeros são conferidos

    CHECK(decodesAs(patched(kOffBlock0, {BLOCK_COUNT - 1}), LoadResult::Ok));
    CHECK(decodesAs(patched(kOffBlock0, {BLOCK_COUNT}), LoadResult::Corrupt));
    CHECK(decodesAs(patched(kOffIndex1, {0x00, 0x80}), LoadResult::Corrupt));  // 32768
    CHECK(decodesAs(patched(kOffIndex0, {0xFF, 0x7F}), LoadResult::Corrupt));  // índice repetido
    // Chunk repetido
    CHECK(decodesAs(patched(kOffChunk1, {0xFD, 0xFF, 0xFF, 0xFF, 0x40, 0, 0, 0}), LoadResult::Corrupt));

    CHECK(decodesAs(patched(kOffCount0, {1, 0}), LoadResult::Corrupt));
    CHECK(decodesAs(patched(kOffCount1, {0xFF, 0xFF}), LoadResult::Corrupt));
    CHECK(decodesAs(patched(kOffChunkCount, {1}), LoadResult::Corrupt));  // sobram bytes
    CHECK(decodesAs(patched(kOffChunkCount, {3}), LoadResult::Corrupt));  // faltam bytes
    CHECK(decodesAs(patched(kOffChunkCount, {0xFF, 0xFF, 0xFF, 0xFF}), LoadResult::Corrupt));
    Bytes extra = kSampleBytes;
    extra.push_back(0);
    CHECK(decodesAs(withCrc(extra), LoadResult::Corrupt));
    // Chunk sem blocos no fim do arquivo
    Bytes empty = kSampleBytes;
    empty.erase(empty.begin() + kOffCount1 + 2, empty.begin() + kOffCount1 + 5);
    empty[kOffCount1] = 0;
    CHECK(decodesAs(withCrc(empty), LoadResult::Corrupt));

    CHECK(decodesAs(patched(kOffFormat, {0, 0}), LoadResult::Corrupt));
    CHECK(decodesAs(futureSave(), LoadResult::NewerVersion));
    CHECK(decodesAs(patched(0, {'v'}), LoadResult::Corrupt));
}

void testFiles() {
    TempDir t;
    const std::string dir = t.path("novo"), path = dir + "/world.vcs";
    SaveData d;
    d.seed = 42;
    CHECK(readSave(path, d) == LoadResult::Missing && d.seed == 42);

    SaveData first = sample(), second = sample();
    second.pos.x = 12.5f;
    second.edits[chunkKey(-8, -1)][77] = BLOCK_COBBLE;
    CHECK(writeSave(path, first));  // cria o diretório
    CHECK(readFile(path) == kSampleBytes);
    CHECK(!exists(path + ".bak"));
    CHECK(writeSave(path, second));
    CHECK(readSave(path, d) == LoadResult::Ok && same(d, second));
    CHECK(readFile(path + ".bak") == kSampleBytes);
    CHECK(!exists(path + ".tmp"));

    // Principal corrompido: usa o backup e guarda o inválido.
    Bytes broken = kSampleBytes;
    broken[50] ^= 0x10;
    writeFile(path, broken);
    CHECK(readSave(path, d) == LoadResult::Ok && same(d, first));
    CHECK(!exists(path) && readFile(path + ".bad") == broken);
    // Estado igual ao de uma queda entre os dois renames: só o .bak existe, e a gravação seguinte o preserva.
    CHECK(readSave(path, d) == LoadResult::Ok && same(d, first));
    CHECK(writeSave(path, second));
    CHECK(readFile(path + ".bak") == kSampleBytes);
    CHECK(readSave(path, d) == LoadResult::Ok && same(d, second));

    // Os dois corrompidos: cada um vai para o seu .bad e `out` fica intacto.
    writeFile(path, broken);
    writeFile(path + ".bak", {1, 2, 3});
    d = SaveData();
    d.seed = 42;
    CHECK(readSave(path, d) == LoadResult::Corrupt && d.seed == 42 && d.edits.empty());
    CHECK(!exists(path) && !exists(path + ".bak"));
    CHECK(readFile(path + ".bad") == broken && readFile(path + ".bak.bad") == Bytes({1, 2, 3}));
    CHECK(readSave(path, d) == LoadResult::Missing);
    writeFile(path, broken);
    CHECK(readSave(path, d) == LoadResult::Corrupt && !exists(path));  // sem backup
}

void testUntouchedFiles() {
    TempDir t;
    const std::string path = t.path("world.vcs");
    SaveData d;
    d.seed = 42;

    // Versão futura: não cai para o backup nem mexe em nada.
    writeFile(path, futureSave());
    writeFile(path + ".bak", kSampleBytes);
    CHECK(readSave(path, d) == LoadResult::NewerVersion && d.seed == 42);
    CHECK(readFile(path) == futureSave() && readFile(path + ".bak") == kSampleBytes && !exists(path + ".bad"));
    // Principal corrompido e backup de versão futura: também fica tudo como está.
    writeFile(path, {9});
    writeFile(path + ".bak", futureSave());
    CHECK(readSave(path, d) == LoadResult::NewerVersion);
    CHECK(readFile(path) == Bytes({9}) && readFile(path + ".bak") == futureSave() && !exists(path + ".bad"));

    // Erro de leitura (aqui, um diretório): idem.
    std::remove(path.c_str());
    mkdir(path.c_str(), 0700);
    writeFile(path + ".bak", kSampleBytes);
    CHECK(readSave(path, d) == LoadResult::IoError && d.seed == 42);
    CHECK(exists(path) && readFile(path + ".bak") == kSampleBytes && !exists(path + ".bad"));
}

void testWriteFailures() {
    TempDir t;
    const std::string path = t.path("world.vcs");
    SaveData other = sample(), d;
    other.seed = 5;
    CHECK(writeSave(path, other));
    CHECK(writeSave(path, sample()));
    const Bytes backup = encodeSave(other);
    auto unchanged = [&] { return readFile(path) == kSampleBytes && readFile(path + ".bak") == backup; };

    // Disco "cheio" no meio da gravação: o write grava só parte e o seguinte falha.
    rlimit old{};
    getrlimit(RLIMIT_FSIZE, &old);
    rlimit small = old;
    small.rlim_cur = 50;
    auto oldHandler = std::signal(SIGXFSZ, SIG_IGN);
    setrlimit(RLIMIT_FSIZE, &small);
    const bool full = writeSave(path, other);
    setrlimit(RLIMIT_FSIZE, &old);
    std::signal(SIGXFSZ, oldHandler);
    CHECK(!full && unchanged() && !exists(path + ".tmp"));

    // Estado que não poderia ser lido de volta não substitui um save bom.
    SaveData bad = sample();
    bad.pos.y = std::numeric_limits<float>::quiet_NaN();
    CHECK(!writeSave(path, bad) && unchanged());

    mkdir((path + ".tmp").c_str(), 0700);  // não dá para criar o .tmp
    CHECK(!writeSave(path, other) && unchanged());
    std::remove((path + ".tmp").c_str());

    // O backup não pode ser substituído: o principal também não é.
    std::remove((path + ".bak").c_str());
    mkdir((path + ".bak").c_str(), 0700);
    CHECK(!writeSave(path, other));
    CHECK(readSave(path, d) == LoadResult::Ok && same(d, sample()));

    CHECK(!writeSave(t.path("a/b/world.vcs"), other));  // só o diretório pai é criado
}

// Duas instâncias da activity no mesmo processo: toda leitura vê um estado completo.
void testConcurrentAccess() {
    TempDir t;
    const std::string path = t.path("world.vcs");
    SaveData a = sample(), b = sample();
    b.seed = 1;
    for (int i = 0; i < 5000; ++i) b.edits[chunkKey(-4, 11)][i] = BLOCK_SAND;
    CHECK(writeSave(path, a));
    int failures[2] = {};
    auto work = [&](int id) {
        for (int i = 0; i < 15; ++i) {
            SaveData d;
            if (!writeSave(path, id ? a : b)) ++failures[id];
            if (readSave(path, d) != LoadResult::Ok || !(same(d, a) || same(d, b))) ++failures[id];
        }
    };
    std::thread other(work, 1);
    work(0);
    other.join();
    CHECK(failures[0] == 0 && failures[1] == 0);
    CHECK(!exists(path + ".bad") && !exists(path + ".bak.bad"));
}
}  // namespace

void runSaveTests() {
    testFormat();
    testDamage();
    testValidation();
    testFiles();
    testUntouchedFiles();
    testWriteFailures();
    testConcurrentAccess();
}
