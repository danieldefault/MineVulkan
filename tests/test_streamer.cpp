// ChunkStreamer: carga em segundo plano, descarte de resultados obsoletos e remalha de edições.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <thread>
#include <vector>

#include "core/chunk_streamer.h"
#include "test_util.h"

namespace {

using Clock = std::chrono::steady_clock;
using Keys = std::set<int64_t>;

// Coordenada de mundo no meio do chunk.
float mid(int c) { return static_cast<float>(c * CHUNK_SIZE + CHUNK_SIZE / 2); }
int ringOf(int cx, int cz, int pcx, int pcz) { return std::max(std::abs(cx - pcx), std::abs(cz - pcz)); }

// Repete step() até done(); o limite só existe para um travamento virar falha em vez de suíte presa.
template <class Done, class Step>
bool pump(Done done, Step step) {
    const auto limit = Clock::now() + std::chrono::seconds(10);
    while (!done()) {
        if (Clock::now() > limit) return false;
        step();
        std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
    return true;
}

// Faz o papel do Game: `gpu` é o que o renderer teria depois de cada frame.
struct Sim {
    World world;
    ChunkStreamer streamer{world};
    std::map<int64_t, ChunkMesh> gpu;
    int pcx = 0, pcz = 0, radius = 0;
    // idle() medido logo após update(). Depois de takeMeshes() as filas podem estar vazias com
    // chunks ainda por pedir, que o limite de 8 deixou de fora.
    bool settled = false;

    explicit Sim(uint32_t seed) : world(seed) {}

    void upload(std::vector<ChunkStreamer::MeshResult> meshes) {
        for (auto& m : meshes) {
            CHECK(world.getChunk(m.cx, m.cz) != nullptr);
            gpu[chunkKey(m.cx, m.cz)] = std::move(m.mesh);
        }
    }
    void frame() {
        streamer.update(mid(pcx), mid(pcz), radius);
        settled = streamer.idle();
        for (int64_t key : world.takeUnloaded()) gpu.erase(key);
        upload(streamer.takeMeshes(8));
        upload(streamer.remeshEdited());
    }
    void load(int cx, int cz, int r) {
        pcx = cx;
        pcz = cz;
        radius = r;
        frame();
        CHECK(pump([&] { return settled; }, [&] { frame(); }));
    }
    bool meshIsCurrent(int cx, int cz) const {
        const auto it = gpu.find(chunkKey(cx, cz));
        if (it == gpu.end() || !world.hasAllNeighbors(cx, cz)) return false;
        const ChunkMesh ref = buildChunkMesh(snapshotChunk(world, cx, cz));
        const ChunkMesh& m = it->second;
        return m.opaqueQuads == ref.opaqueQuads && m.verts.size() == ref.verts.size() &&
               std::memcmp(m.verts.data(), ref.verts.data(), ref.verts.size() * sizeof(ChunkVertex)) == 0;
    }
    // Tudo no raio com a malha certa, e nenhuma malha de chunk que já não existe.
    void checkLoaded() const {
        int wrong = 0, orphans = 0;
        for (int dz = -radius; dz <= radius; ++dz)
            for (int dx = -radius; dx <= radius; ++dx) wrong += !meshIsCurrent(pcx + dx, pcz + dz);
        for (const auto& e : gpu) orphans += !world.getChunk(chunkKeyX(e.first), chunkKeyZ(e.first));
        CHECK(wrong == 0);
        CHECK(orphans == 0);
    }
};

Keys keysOf(const std::vector<ChunkStreamer::MeshResult>& meshes) {
    Keys keys;
    for (const auto& m : meshes) keys.insert(chunkKey(m.cx, m.cz));
    CHECK(keys.size() == meshes.size());
    return keys;
}

void testLoad() {
    Sim s(3);
    s.load(-5, 2, 3);
    s.checkLoaded();
    CHECK(s.gpu.size() == 49);              // raio 3
    CHECK(s.world.chunks().size() == 81);  // raio 3 + anel extra de dados

    // Parado, não há trabalho novo.
    s.streamer.update(mid(-5), mid(2), 3);
    CHECK(s.streamer.idle());
}

// Filas de no máximo 8 pedidos. As esperas dão tempo de a fila inteira aparecer se o limite sumir.
void testLimits() {
    World w(3);
    ChunkStreamer streamer(w);
    streamer.update(mid(3), mid(-6), 2);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    streamer.update(mid(3), mid(-6), 2);
    CHECK(w.chunks().size() <= 8);

    // Sem retirar malhas, os outros 17 chunks do raio esperam pela fila, não por remeshEdited().
    auto requested = [&] {
        int n = 0;
        for (const auto& e : w.chunks()) n += e.second->meshTicket != 0;
        return n;
    };
    CHECK(pump([&] { return w.chunks().size() == 49; }, [&] { streamer.update(mid(3), mid(-6), 2); }));
    CHECK(requested() == 8);
    CHECK(streamer.remeshEdited().empty());
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    size_t taken = streamer.takeMeshes(3).size();
    CHECK(taken <= 3);

    // Raio menor: os chunks de fora continuam carregados, mas não ganham malha.
    bool settled = false;
    CHECK(pump([&] { return settled; }, [&] {
        streamer.update(mid(3), mid(-6), 1);
        settled = streamer.idle();
        taken += streamer.takeMeshes(8).size();
    }));
    CHECK(w.chunks().size() == 49 && requested() == 9 && taken == 9);
}

// Blocos negativos: o centro é o chunk que contém a posição, não o truncado em direção a zero.
void testCenter() {
    World w(3);
    ChunkStreamer streamer(w);
    CHECK(pump([&] { return !w.chunks().empty() && streamer.idle(); }, [&] {
        streamer.update(-0.5f, 32.0f, 0);
        streamer.takeMeshes(8);
    }));
    CHECK(w.chunks().size() == 9 && w.hasAllNeighbors(-1, 2));
}

void testNearestFirst() {
    World w(7);
    ChunkStreamer streamer(w);
    const int pcx = 4, pcz = -9, r = 3;
    int meshed = 0, lastRing = 0;
    bool genInOrder = true, meshInOrder = true;
    CHECK(pump([&] { return !w.chunks().empty() && streamer.idle(); }, [&] {
        streamer.update(mid(pcx), mid(pcz), r);
        // Se já há chunk no anel n, todos os anéis menores estão completos.
        int count[r + 2] = {}, farthest = 0;
        for (const auto& e : w.chunks()) {
            const int ring = ringOf(chunkKeyX(e.first), chunkKeyZ(e.first), pcx, pcz);
            ++count[ring];
            farthest = std::max(farthest, ring);
        }
        for (int ring = 0; ring < farthest; ++ring) genInOrder &= count[ring] == std::max(1, 8 * ring);
        for (const auto& m : streamer.takeMeshes(3)) {
            const int ring = ringOf(m.cx, m.cz, pcx, pcz);
            meshInOrder &= ring >= lastRing;
            lastRing = ring;
            ++meshed;
        }
    }));
    CHECK(genInOrder);
    CHECK(meshInOrder);
    CHECK(meshed == 49 && lastRing == r);
}

// Chunks pedidos antes de um teletransporte não entram no mundo nem viram malha.
void testLeaveBeforeGenerated() {
    Sim s(11);
    s.radius = 2;
    s.pcx = 90;
    s.streamer.update(mid(90), mid(0), 2);  // 8 pedidos
    CHECK(!s.streamer.idle() && s.world.chunks().empty());
    s.load(-90, 6, 2);
    s.checkLoaded();
    CHECK(s.world.chunks().size() == 49);
    for (const auto& e : s.world.chunks()) CHECK(ringOf(chunkKeyX(e.first), chunkKeyZ(e.first), -90, 6) <= 3);
}

// Chunk descarregado e recarregado com a malha antiga ainda na fila: ela não vale para o novo.
void testReloadDropsOldMesh() {
    World w(11);
    ChunkStreamer streamer(w);
    const int cx = -2, cz = 5;
    auto requested = [&] { const Chunk* c = w.getChunk(cx, cz); return c && c->meshTicket != 0; };
    CHECK(pump(requested, [&] { streamer.update(mid(cx), mid(cz), 0); }));
    const uint32_t oldTicket = w.getChunk(cx, cz)->meshTicket;
    streamer.update(mid(40), mid(cz), 0);
    CHECK(w.getChunk(cx, cz) == nullptr);
    CHECK(pump(requested, [&] { streamer.update(mid(cx), mid(cz), 0); }));
    CHECK(w.getChunk(cx, cz)->meshTicket != oldTicket);

    int delivered = 0;
    CHECK(pump([&] { return streamer.idle(); }, [&] {
        streamer.update(mid(cx), mid(cz), 0);
        for (const auto& m : streamer.takeMeshes(8)) delivered += m.cx == cx && m.cz == cz;
    }));
    CHECK(delivered == 1);
}

// Passeio com teletransportes e edições durante a carga: no fim a GPU tem exatamente o esperado.
void testTeleports() {
    Sim s(1337);
    std::mt19937 rng(5);
    auto pick = [&](int lo, int hi) { return lo + static_cast<int>(rng() % static_cast<uint32_t>(hi - lo + 1)); };
    s.radius = 3;
    for (int f = 0; f < 240; ++f) {
        if (f % 12 == 11) {
            s.pcx += pick(0, 1) ? 30 : -30;
            s.pcz += pick(-3, 3);
        } else if (f % 3 == 0) {
            s.pcx += pick(-1, 1);
        }
        const int x = s.pcx * CHUNK_SIZE + pick(-24, 40), z = s.pcz * CHUNK_SIZE + pick(-24, 40);
        s.world.setBlock(x, pick(40, 70), z, pick(0, 1) ? BLOCK_AIR : BLOCK_PLANKS);
        s.frame();
        if (f % 4 == 0) std::this_thread::sleep_for(std::chrono::microseconds(300));
    }
    s.load(s.pcx, s.pcz, 3);
    s.checkLoaded();
}

// Sair do raio de malha sem descarregar e voltar: a malha continua valendo, e uma edição feita
// lá fora aparece na volta.
void testStepOutAndBack() {
    const int cx = 4, cz = -5, x = cx * CHUNK_SIZE + 7, z = cz * CHUNK_SIZE + 9;
    // A 1 chunk do raio os vizinhos continuam lá; a 2, parte do 3x3 já foi descarregada.
    for (int away = 1; away <= 2; ++away) {
        Sim s(21);
        s.load(6, -4, 2);
        s.load(6 + away, -4, 2);
        CHECK(s.world.getChunk(cx, cz) && s.gpu.count(chunkKey(cx, cz)));
        CHECK(s.world.hasAllNeighbors(cx, cz) == (away == 1));
        CHECK(s.world.setBlock(x, s.world.terrain().height(x, z) + 3, z, BLOCK_PLANKS));
        CHECK(s.streamer.remeshEdited().empty());
        CHECK(s.world.getChunk(cx, cz)->meshDirty);
        s.load(6, -4, 2);
        s.checkLoaded();
        CHECK(!s.world.getChunk(cx, cz)->meshDirty);
    }
}

// Editar com a malha em voo: o resultado antigo nunca chega depois do novo.
void testEditDuringJob() {
    Sim s(9);
    const int cx = -3, cz = 1;
    CHECK(pump([&] { const Chunk* c = s.world.getChunk(cx, cz); return c && c->meshTicket != 0; },
               [&] { s.streamer.update(mid(cx), mid(cz), 1); }));
    CHECK(!s.world.getChunk(cx, cz)->meshDirty);
    const int x = cx * CHUNK_SIZE + 5, z = cz * CHUNK_SIZE + 10;
    CHECK(s.world.setBlock(x, s.world.terrain().height(x, z) + 4, z, BLOCK_STONE));
    // update() antes da remalha não pode levar a edição para a fila.
    s.streamer.update(mid(cx), mid(cz), 1);
    auto fresh = s.streamer.remeshEdited();
    CHECK(keysOf(fresh) == Keys{chunkKey(cx, cz)});
    s.upload(std::move(fresh));

    bool replaced = false, settled = false;
    CHECK(pump([&] { return settled; }, [&] {
        s.streamer.update(mid(cx), mid(cz), 1);
        settled = s.streamer.idle();
        auto meshes = s.streamer.takeMeshes(8);
        replaced |= keysOf(meshes).count(chunkKey(cx, cz)) != 0;
        s.upload(std::move(meshes));
    }));
    CHECK(!replaced);
    s.pcx = cx;
    s.pcz = cz;
    s.radius = 1;
    s.checkLoaded();
}

void testEditAtCorner() {
    Sim s(13);
    s.load(-2, 3, 1);
    // Canto -X/+Z do chunk (-2, 3): as quatro malhas mudam juntas.
    const int x = -2 * CHUNK_SIZE, z = 3 * CHUNK_SIZE + CHUNK_SIZE - 1, y = s.world.terrain().height(x, z);
    CHECK(s.world.setBlock(x, y, z, BLOCK_AIR));
    auto meshes = s.streamer.remeshEdited();
    CHECK(keysOf(meshes) == (Keys{chunkKey(-2, 3), chunkKey(-3, 3), chunkKey(-2, 4), chunkKey(-3, 4)}));
    s.upload(std::move(meshes));
    s.checkLoaded();
    CHECK(s.streamer.remeshEdited().empty());
    CHECK(s.streamer.idle());

    // Na borda do raio, o vizinho sem malha não entra.
    CHECK(s.world.setBlock(-3 * CHUNK_SIZE, 90, 3 * CHUNK_SIZE + 6, BLOCK_STONE));
    CHECK(s.world.getChunk(-4, 3)->meshDirty);
    CHECK(keysOf(s.streamer.remeshEdited()) == Keys{chunkKey(-3, 3)});
}

void testEditsSurviveUnload() {
    Sim s(5);
    s.load(-1, 2, 1);
    const int x = -13, z = 35, h = s.world.terrain().height(x, z);
    CHECK(s.world.setBlock(x, h + 5, z, BLOCK_PLANKS));
    CHECK(s.world.setBlock(x, h, z, BLOCK_AIR));
    s.load(30, 2, 1);
    CHECK(s.world.getChunk(-1, 2) == nullptr);
    s.load(-1, 2, 1);
    CHECK(s.world.getBlock(x, h + 5, z) == BLOCK_PLANKS);
    CHECK(s.world.getBlock(x, h, z) == BLOCK_AIR);
    s.checkLoaded();
}

// Destruir descarta a fila. Mede CPU do processo, não relógio: quem esvazia a fila gasta sempre as
// 8 gerações, por mais que a máquina interrompa as threads. Quem a descarta pode gastá-las se o
// worker terminar antes da destruição, daí as tentativas.
void testDestroyDiscardsQueue() {
    World w(17);
    std::clock_t queueCpu = std::numeric_limits<std::clock_t>::max();
    for (int i = 0; i < 10; ++i) {
        const std::clock_t start = std::clock();
        for (int n = 0; n < 8; ++n) {
            auto c = std::make_unique<Chunk>();
            c->cx = -7 + n;
            w.terrain().fill(*c);
        }
        queueCpu = std::min(queueCpu, std::clock() - start);
    }
    bool discarded = false;
    for (int i = 0; i < 300 && !discarded; ++i) {
        const std::clock_t start = std::clock();
        auto streamer = std::make_unique<ChunkStreamer>(w);
        streamer->update(mid(-7), mid(4), 4);
        CHECK(!streamer->idle());
        streamer.reset();
        discarded = std::clock() - start < queueCpu / 2;
    }
    CHECK(discarded);
}

}  // namespace

void runStreamerTests() {
    testLoad();
    testLimits();
    testCenter();
    testNearestFirst();
    testLeaveBeforeGenerated();
    testReloadDropsOldMesh();
    testTeleports();
    testStepOutAndBack();
    testEditDuringJob();
    testEditAtCorner();
    testEditsSurviveUnload();
    testDestroyDiscardsQueue();
}
