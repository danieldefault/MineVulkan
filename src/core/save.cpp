#include "save.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "log.h"

// Formato 1, little-endian, campo a campo:
//    0  "VCSV"
//    4  u16 formato (1)
//    6  u16 versão do gerador de terreno
//    8  u32 seed
//   12  f32 x, y, z, yaw, pitch
//   32  u8  slot da hotbar, 3 bytes zero
//   36  u32 nChunks
//   40  nChunks × { i32 cx; i32 cz; u16 n (1..32768); n × { u16 Chunk::index; u8 bloco } }
//  fim  u32 CRC32 de tudo que vem antes
// Chunks e índices saem ordenados, então o mesmo estado gera sempre os mesmos bytes.
// Formatos futuros devem manter "VCSV", a versão no byte 4 e o CRC32 no fim: é o que
// permite distinguir um arquivo mais novo de um campo de versão corrompido.

namespace {
constexpr uint8_t kMagic[4] = {'V', 'C', 'S', 'V'};
constexpr uint16_t kFormat = 1;
constexpr size_t kMinSize = sizeof(kMagic) + sizeof(kFormat) + sizeof(uint32_t);
constexpr float kMaxHorizontal = 1e6f;  // acima disto a precisão do float já não serve para jogar
constexpr float kMaxY = 256.0f;

uint32_t crc32(const uint8_t* p, size_t size) {
    uint32_t crc = ~0u;
    for (size_t i = 0; i < size; ++i) {
        crc ^= p[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (crc & 1 ? 0xEDB88320u : 0u);
    }
    return ~crc;
}

template <typename T>  // T sem sinal
void put(std::vector<uint8_t>& out, T v) {
    for (size_t i = 0; i < sizeof(T); ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
}
void putFloat(std::vector<uint8_t>& out, float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, sizeof(bits));
    put(out, bits);
}

// Depois do primeiro acesso além do fim, `ok` fica falso e toda leitura devolve 0.
struct Reader {
    const uint8_t* p;
    const uint8_t* end;
    bool ok = true;

    template <typename T>  // T sem sinal
    T get() {
        if (static_cast<size_t>(end - p) < sizeof(T)) {
            ok = false;
            p = end;
            return 0;
        }
        T v = 0;
        for (size_t i = 0; i < sizeof(T); ++i) v = static_cast<T>(v | static_cast<T>(*p++) << (8 * i));
        return v;
    }
    float getFloat() {
        uint32_t bits = get<uint32_t>();
        float v;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }
};

// No Android duas activities podem coexistir no mesmo processo: a nova não pode ler
// (nem gravar) no meio da gravação da antiga.
std::mutex g_fileMutex;

bool writeFile(const std::string& path, const std::vector<uint8_t>& bytes) {
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    size_t done = 0;
    while (done < bytes.size()) {
        ssize_t n = write(fd, bytes.data() + done, bytes.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        done += static_cast<size_t>(n);
    }
    bool ok = done == bytes.size() && fsync(fd) == 0;
    int err = errno;
    close(fd);
    errno = err;
    return ok;
}

LoadResult loadFile(const std::string& path, SaveData& out) {
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0 && errno == ENOENT) return LoadResult::Missing;
    std::vector<uint8_t> bytes;
    ssize_t n = fd < 0 ? -1 : 1;
    while (n > 0) {
        uint8_t buf[16384];
        do n = read(fd, buf, sizeof(buf));
        while (n < 0 && errno == EINTR);
        if (n > 0) bytes.insert(bytes.end(), buf, buf + n);
    }
    if (n < 0) LOGE("Save: erro ao ler %s: %s", path.c_str(), std::strerror(errno));
    if (fd >= 0) close(fd);
    return n < 0 ? LoadResult::IoError : decodeSave(bytes, out);
}

void setAside(const std::string& path) {
    const std::string bad = path + ".bad";
    if (std::rename(path.c_str(), bad.c_str()) == 0)
        LOGW("Save: %s inválido, renomeado para %s", path.c_str(), bad.c_str());
    else
        LOGE("Save: %s inválido e não pôde ser renomeado: %s", path.c_str(), std::strerror(errno));
}
}  // namespace

std::vector<uint8_t> encodeSave(const SaveData& data) {
    std::vector<uint8_t> out(kMagic, kMagic + sizeof(kMagic));
    put(out, kFormat);
    put(out, data.worldGenVersion);
    put(out, data.seed);
    for (float v : {data.pos.x, data.pos.y, data.pos.z, data.yaw, data.pitch}) putFloat(out, v);
    put<uint32_t>(out, data.slot);  // slot + 3 zeros

    std::vector<int64_t> keys;
    for (const auto& chunk : data.edits)
        if (!chunk.second.empty()) keys.push_back(chunk.first);
    std::sort(keys.begin(), keys.end());
    put(out, static_cast<uint32_t>(keys.size()));
    for (int64_t key : keys) {
        const ChunkEdits& edits = data.edits.at(key);
        std::vector<std::pair<int, uint8_t>> blocks(edits.begin(), edits.end());
        std::sort(blocks.begin(), blocks.end());
        put(out, static_cast<uint32_t>(chunkKeyX(key)));
        put(out, static_cast<uint32_t>(chunkKeyZ(key)));
        put(out, static_cast<uint16_t>(blocks.size()));
        for (const auto& b : blocks) {
            put(out, static_cast<uint16_t>(b.first));
            put(out, b.second);
        }
    }
    put(out, crc32(out.data(), out.size()));
    return out;
}

LoadResult decodeSave(const std::vector<uint8_t>& bytes, SaveData& out) {
    if (bytes.size() < kMinSize || !std::equal(kMagic, kMagic + sizeof(kMagic), bytes.begin()))
        return LoadResult::Corrupt;
    const uint8_t* crcPos = bytes.data() + bytes.size() - sizeof(uint32_t);
    Reader crc{crcPos, crcPos + sizeof(uint32_t)};
    if (crc.get<uint32_t>() != crc32(bytes.data(), bytes.size() - sizeof(uint32_t))) return LoadResult::Corrupt;

    Reader r{bytes.data() + sizeof(kMagic), crcPos};
    const uint16_t format = r.get<uint16_t>();
    if (format > kFormat) return LoadResult::NewerVersion;
    if (format != kFormat) return LoadResult::Corrupt;

    SaveData d;
    d.worldGenVersion = r.get<uint16_t>();
    d.seed = r.get<uint32_t>();
    for (float* v : {&d.pos.x, &d.pos.y, &d.pos.z, &d.yaw, &d.pitch}) {
        *v = r.getFloat();
        if (!std::isfinite(*v)) return LoadResult::Corrupt;
    }
    if (std::fabs(d.pos.x) > kMaxHorizontal || std::fabs(d.pos.z) > kMaxHorizontal) return LoadResult::Corrupt;
    if (d.pos.y < 0.0f || d.pos.y > kMaxY) return LoadResult::Corrupt;
    const uint32_t slot = r.get<uint32_t>();  // inclui os 3 zeros
    if (slot > 0xFF) return LoadResult::Corrupt;  // o tamanho da hotbar pode mudar: quem usa limita o slot
    d.slot = static_cast<uint8_t>(slot);

    const uint32_t chunkCount = r.get<uint32_t>();
    for (uint32_t i = 0; i < chunkCount; ++i) {
        const int cx = static_cast<int32_t>(r.get<uint32_t>());
        const int cz = static_cast<int32_t>(r.get<uint32_t>());
        const int n = r.get<uint16_t>();
        if (n < 1 || n > CHUNK_VOLUME) return LoadResult::Corrupt;  // n = 0 também se o arquivo acabou
        auto chunk = d.edits.try_emplace(chunkKey(cx, cz));
        if (!chunk.second) return LoadResult::Corrupt;
        for (int j = 0; j < n; ++j) {
            const int index = r.get<uint16_t>();
            const uint8_t block = r.get<uint8_t>();
            if (!r.ok || index >= CHUNK_VOLUME || block >= BLOCK_COUNT) return LoadResult::Corrupt;
            if (!chunk.first->second.emplace(index, block).second) return LoadResult::Corrupt;
        }
    }
    if (!r.ok || r.p != r.end) return LoadResult::Corrupt;
    out = std::move(d);
    return LoadResult::Ok;
}

bool writeSave(const std::string& path, const SaveData& data) {
    const std::vector<uint8_t> bytes = encodeSave(data);
    SaveData check;
    if (decodeSave(bytes, check) != LoadResult::Ok) {  // ex.: posição NaN; não troca um save bom por um ilegível
        LOGE("Save: estado inválido, %s não foi gravado", path.c_str());
        return false;
    }

    std::lock_guard<std::mutex> lock(g_fileMutex);
    const size_t slash = path.rfind('/');
    const std::string dir = slash == std::string::npos ? "." : path.substr(0, std::max<size_t>(slash, 1));
    mkdir(dir.c_str(), 0700);  // normalmente já existe; outro erro aparece ao abrir o .tmp

    const std::string tmp = path + ".tmp", backup = path + ".bak";
    // Se a queda (ou o erro) for entre os dois renames, readSave encontra o anterior no .bak.
    if (!writeFile(tmp, bytes) || (std::rename(path.c_str(), backup.c_str()) != 0 && errno != ENOENT) ||
        std::rename(tmp.c_str(), path.c_str()) != 0) {
        LOGE("Save: erro ao gravar %s: %s", path.c_str(), std::strerror(errno));
        unlink(tmp.c_str());
        return false;
    }
    // Torna os renames duráveis. O arquivo novo já está no lugar: falhar aqui não é erro de gravação.
    int fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0 || fsync(fd) != 0) LOGW("Save: fsync de %s falhou: %s", dir.c_str(), std::strerror(errno));
    if (fd >= 0) close(fd);
    return true;
}

LoadResult readSave(const std::string& path, SaveData& out) {
    std::lock_guard<std::mutex> lock(g_fileMutex);
    const LoadResult primary = loadFile(path, out);
    if (primary != LoadResult::Missing && primary != LoadResult::Corrupt) return primary;

    const std::string backup = path + ".bak";
    const LoadResult bak = loadFile(backup, out);
    if (bak == LoadResult::NewerVersion || bak == LoadResult::IoError) return bak;  // nada é renomeado
    if (primary == LoadResult::Corrupt) setAside(path);
    if (bak == LoadResult::Corrupt) setAside(backup);
    if (bak == LoadResult::Ok) LOGW("Save: usando o backup %s", backup.c_str());
    return bak == LoadResult::Missing ? primary : bak;
}
