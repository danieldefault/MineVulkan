#include "chunk_streamer.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <utility>

ChunkStreamer::ChunkStreamer(World& world) : world_(world), thread_([this] { run(); }) {}

ChunkStreamer::~ChunkStreamer() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    wake_.notify_one();
    thread_.join();
}

// Uma exceção aqui (falta de memória) encerra o programa por std::terminate, de propósito:
// engoli-la deixaria um pedido pendente para sempre e um buraco silencioso no mundo.
void ChunkStreamer::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return stop_ || !meshJobs_.empty() || !genJobs_.empty(); });
        if (stop_) return;
        // Malha primeiro: é o que aparece na tela, e só existe pedido se os vizinhos já chegaram.
        if (!meshJobs_.empty()) {
            const MeshJob job = std::move(meshJobs_.front());
            meshJobs_.pop_front();
            lock.unlock();
            MeshDone done{job.ticket, {job.cx, job.cz, buildChunkMesh(job.snap)}};
            lock.lock();
            meshDone_.push_back(std::move(done));
        } else {
            const int64_t key = genJobs_.front();
            genJobs_.pop_front();
            lock.unlock();
            auto chunk = std::make_unique<Chunk>();
            chunk->cx = chunkKeyX(key);
            chunk->cz = chunkKeyZ(key);
            world_.terrain().fill(*chunk);
            lock.lock();
            genDone_.push_back(std::move(chunk));
        }
    }
}

int ChunkStreamer::distance(int cx, int cz) const {
    return std::max(std::abs(cx - centerX_), std::abs(cz - centerZ_));
}

void ChunkStreamer::update(float px, float pz, int radius) {
    centerX_ = floorDiv(static_cast<int>(std::floor(px)), CHUNK_SIZE);
    centerZ_ = floorDiv(static_cast<int>(std::floor(pz)), CHUNK_SIZE);
    radius_ = radius;

    if (!pendingGen_.empty()) {
        std::vector<std::unique_ptr<Chunk>> done;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            done.swap(genDone_);
        }
        for (auto& chunk : done) {
            pendingGen_.erase(chunkKey(chunk->cx, chunk->cz));
            world_.insertChunk(std::move(chunk));
        }
    }
    // Depois de inserir: descarta também o que ficou longe enquanto era gerado.
    world_.unloadFar(centerX_, centerZ_, radius + 2);

    std::vector<int64_t> gens;
    std::vector<MeshJob> meshes;
    for (int ring = 0; ring <= radius + 1; ++ring) {
        for (int dz = -ring; dz <= ring; ++dz) {
            const int step = std::abs(dz) == ring ? 1 : 2 * ring;  // só o contorno do anel
            for (int dx = -ring; dx <= ring; dx += step) {
                const int cx = centerX_ + dx, cz = centerZ_ + dz;
                Chunk* c = world_.getChunk(cx, cz);
                if (!c) {
                    if (pendingGen_.size() < kMaxGenInFlight && pendingGen_.insert(chunkKey(cx, cz)).second)
                        gens.push_back(chunkKey(cx, cz));
                } else if (c->meshTicket == 0 && ring <= radius && meshInFlight_ < kMaxMeshInFlight &&
                           world_.hasAllNeighbors(cx, cz)) {
                    c->meshTicket = ++nextTicket_;
                    c->meshDirty = false;  // limpar só ao receber perderia edições feitas até lá
                    meshes.push_back({cx, cz, c->meshTicket, snapshotChunk(world_, cx, cz)});
                    ++meshInFlight_;
                }
            }
        }
    }
    if (gens.empty() && meshes.empty()) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        genJobs_.insert(genJobs_.end(), gens.begin(), gens.end());
        std::move(meshes.begin(), meshes.end(), std::back_inserter(meshJobs_));
    }
    wake_.notify_one();
}

std::vector<ChunkStreamer::MeshResult> ChunkStreamer::takeMeshes(size_t maxCount) {
    std::vector<MeshResult> out;
    if (meshInFlight_ == 0) return out;
    std::lock_guard<std::mutex> lock(mutex_);
    while (out.size() < maxCount && !meshDone_.empty()) {
        MeshDone& done = meshDone_.front();
        // Obsoleto se o chunk foi descarregado (mesmo que já tenha voltado) ou remalhado depois.
        const Chunk* c = world_.getChunk(done.result.cx, done.result.cz);
        if (c && c->meshTicket == done.ticket) out.push_back(std::move(done.result));
        meshDone_.pop_front();
        --meshInFlight_;
    }
    return out;
}

std::vector<ChunkStreamer::MeshResult> ChunkStreamer::remeshEdited() {
    std::vector<MeshResult> out;
    for (const auto& entry : world_.chunks()) {
        Chunk& c = *entry.second;
        if (!c.meshDirty || c.meshTicket == 0 || distance(c.cx, c.cz) > radius_) continue;
        if (!world_.hasAllNeighbors(c.cx, c.cz)) continue;
        c.meshTicket = ++nextTicket_;  // invalida a malha antiga que ainda estiver na fila
        c.meshDirty = false;
        out.push_back({c.cx, c.cz, buildChunkMesh(snapshotChunk(world_, c.cx, c.cz))});
    }
    return out;
}

bool ChunkStreamer::idle() const { return pendingGen_.empty() && meshInFlight_ == 0; }
