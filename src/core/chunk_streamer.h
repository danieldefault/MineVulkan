#pragma once
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <vector>

#include "mesher.h"
#include "world.h"

// Gera e malha chunks em uma thread de trabalho, mantendo o World só na thread principal.
// O worker recebe cópias (coordenadas ou ChunkSnapshot) e devolve resultados; nunca toca
// no World além do TerrainGenerator, que é imutável. Todos os métodos públicos são da
// thread principal.
class ChunkStreamer {
public:
    struct MeshResult {
        int cx = 0, cz = 0;
        ChunkMesh mesh;
    };

    explicit ChunkStreamer(World& world);  // inicia a thread
    ~ChunkStreamer();                      // descarta a fila, espera no máximo o job atual
    ChunkStreamer(const ChunkStreamer&) = delete;
    ChunkStreamer& operator=(const ChunkStreamer&) = delete;

    // Uma vez por frame: insere chunks prontos, descarrega os além de radius + 2 e pede os
    // que faltam, mais próximos primeiro. Chunks existem até radius + 1 (a malha exige os 8
    // vizinhos) e ganham malha até radius. Aqui só a primeira malha de cada chunk é pedida;
    // refazê-la após uma edição é sempre com remeshEdited().
    void update(float px, float pz, int radius);

    // Retira até maxCount malhas prontas e ainda válidas, para enviar à GPU.
    std::vector<MeshResult> takeMeshes(size_t maxCount);

    // Malha agora, de forma síncrona, os chunks alterados por edição que já tinham malha
    // pronta ou pedida (1 a 4): todos mudam no mesmo frame, sem fresta na borda nem espera
    // na fila. Chamar uma vez por frame, depois das edições. Um chunk editado além do raio
    // de malha fica para quando voltar ao raio.
    std::vector<MeshResult> remeshEdited();

    // Nada na fila, em execução ou aguardando retirada (testes). Só logo após update() isso significa
    // que a carga terminou.
    bool idle() const;

private:
    struct MeshJob {
        int cx, cz;
        uint32_t ticket;
        ChunkSnapshot snap;
    };
    struct MeshDone {
        uint32_t ticket;
        MeshResult result;
    };
    // Filas curtas: dispensam cancelamento e prioridades quando o jogador se move.
    static constexpr size_t kMaxGenInFlight = 8;
    static constexpr size_t kMaxMeshInFlight = 8;

    void run();
    int distance(int cx, int cz) const;  // de Chebyshev, ao centro do último update()

    World& world_;
    int centerX_ = 0, centerZ_ = 0, radius_ = -1;  // do último update()
    uint32_t nextTicket_ = 0;
    std::unordered_set<int64_t> pendingGen_;  // pedidos ainda não inseridos (thread principal)
    size_t meshInFlight_ = 0;                 // pedidos ainda não retirados (thread principal)

    std::mutex mutex_;  // protege tudo abaixo
    std::condition_variable wake_;
    std::deque<int64_t> genJobs_;
    std::deque<MeshJob> meshJobs_;
    std::vector<std::unique_ptr<Chunk>> genDone_;
    std::deque<MeshDone> meshDone_;
    bool stop_ = false;

    std::thread thread_;  // último membro: só começa com o resto construído
};
