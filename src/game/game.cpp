#include "game.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/log.h"
#include "core/texture_gen.h"

namespace {
constexpr double kFixedStep = 1.0 / 60.0;
constexpr double kMaxFrameTime = 0.1;  // s simulados por frame: uma travada não vira uma rajada de passos
constexpr double kAutosaveSeconds = 30.0;
constexpr double kStatsSeconds = 2.0;
// Mover-se ou girar menos que isto não justifica gravar.
constexpr float kMinSavedMove = 0.5f;  // blocos
constexpr float kMinSavedLook = 0.1f;  // rad
constexpr float kReach = 6.0f;
constexpr int kSpawnChunks = 2;  // raio, em chunks, gerado antes do primeiro frame
constexpr int kIconSize = kTileSize / 2;  // mip 1

int blockCoord(float v) { return static_cast<int>(std::floor(v)); }
int chunkCoord(float v) { return floorDiv(blockCoord(v), CHUNK_SIZE); }

bool bodyInsideBlock(const World& world, const Player& player) {
    const Vec3& p = player.pos;
    for (int y = blockCoord(p.y); y <= blockCoord(p.y + Player::kHeight); ++y)
        for (int z = blockCoord(p.z - Player::kHalfWidth); z <= blockCoord(p.z + Player::kHalfWidth); ++z)
            for (int x = blockCoord(p.x - Player::kHalfWidth); x <= blockCoord(p.x + Player::kHalfWidth); ++x)
                if (world.isSolidForPhysics(x, y, z) && player.overlapsBlock(x, y, z)) return true;
    return false;
}
}  // namespace

Game::LoadedState Game::loadState(const GameConfig& cfg) {
    LoadedState s;
    if (!cfg.savePath.empty()) {
        const LoadResult r = readSave(cfg.savePath, s.data);
        s.restored = r == LoadResult::Ok;
        s.saveEnabled = r != LoadResult::NewerVersion && r != LoadResult::IoError;
        if (!s.saveEnabled) LOGW("%s não pôde ser carregado: mundo novo, que não será salvo", cfg.savePath.c_str());
    }
    if (!s.restored) s.data.seed = cfg.seed;
    return s;
}

Game::Game(Renderer& renderer, const GameConfig& cfg) : Game(renderer, cfg, loadState(cfg)) {}

Game::Game(Renderer& renderer, const GameConfig& cfg, LoadedState state)
    : renderer_(renderer), cfg_(cfg), world_(state.data.seed), streamer_(world_), saveEnabled_(state.saveEnabled) {
    const SaveData& saved = state.data;
    int sx = cfg.spawnX, sz = cfg.spawnZ;
    if (state.restored) {
        LOGI("Mundo restaurado: semente %u, %zu chunk(s) editado(s)", saved.seed, saved.edits.size());
        if (saved.worldGenVersion != kWorldGenVersion)
            LOGW("Save feito com o gerador de terreno %u (atual: %u): construções podem ficar deslocadas",
                 static_cast<unsigned>(saved.worldGenVersion), static_cast<unsigned>(kWorldGenVersion));
        sx = blockCoord(saved.pos.x);
        sz = blockCoord(saved.pos.z);
        world_.restoreEdits(std::move(state.data.edits));
    } else {
        world_.terrain().findLand(sx, sz, 2048);
    }

    // Arredores gerados de forma síncrona: a física e findSpawnY precisam deles.
    const int scx = floorDiv(sx, CHUNK_SIZE), scz = floorDiv(sz, CHUNK_SIZE);
    for (int dz = -kSpawnChunks; dz <= kSpawnChunks; ++dz)
        for (int dx = -kSpawnChunks; dx <= kSpawnChunks; ++dx) world_.generateChunk(scx + dx, scz + dz);

    if (state.restored) {
        player_.pos = saved.pos;
        player_.applyLook(saved.yaw, saved.pitch);
        selected_ = std::min<int>(saved.slot, kHotbarSize - 1);
        // O terreno pode ter mudado (outro gerador); a física só ejetaria de lado ou aos saltos.
        while (bodyInsideBlock(world_, player_)) player_.pos.y = std::floor(player_.pos.y) + 1.0f;
    } else {
        player_.pos = Vec3(sx + 0.5f, static_cast<float>(world_.findSpawnY(sx, sz)), sz + 0.5f);
        player_.applyLook(cfg.spawnYaw, cfg.spawnPitch);
    }
    prevPos_ = savedPos_ = player_.pos;
    savedYaw_ = player_.yaw;
    savedPitch_ = player_.pitch;
    savedSlot_ = selected_;
}

void Game::onRendererReady() {
    lastTime_ = -1.0;
    touch_.setScreen(renderer_.logicalWidth(), renderer_.logicalHeight(), kHotbarSize, cfg_.hudMaxUnit);
    if (texturesUploaded_) return;
    const MipChain mips = buildMipChain(generateBlockTextures(), TILE_COUNT);
    renderer_.uploadBlockTextures(mips.data, TILE_COUNT);
    for (uint8_t block : kHotbar) {
        const auto icon = mips.data[1].begin() + blockTile(block, 0) * kIconSize * kIconSize;
        hotbarIcons_.insert(hotbarIcons_.end(), icon, icon + kIconSize * kIconSize);
    }
    texturesUploaded_ = true;
}

void Game::cancelInput() {
    touch_.onCancelAll();
    jumpQueued_ = false;
    lastTime_ = -1.0;  // no Android o laço para até o foco voltar: esse tempo não é uma travada
}

void Game::saveIfDirty() {
    if (!saveEnabled_) return;
    if (world_.editRevision() == savedRevision_ && selected_ == savedSlot_ &&
        length(player_.pos - savedPos_) <= kMinSavedMove && std::fabs(player_.yaw - savedYaw_) <= kMinSavedLook &&
        std::fabs(player_.pitch - savedPitch_) <= kMinSavedLook)
        return;
    SaveData data;
    data.seed = world_.terrain().seed();
    data.pos = player_.pos;
    data.yaw = player_.yaw;
    data.pitch = player_.pitch;
    data.slot = static_cast<uint8_t>(selected_);
    data.edits = world_.edits();
    if (!writeSave(cfg_.savePath, data)) return;  // segue sujo: tenta de novo na próxima vez
    savedRevision_ = world_.editRevision();
    savedPos_ = player_.pos;
    savedYaw_ = player_.yaw;
    savedPitch_ = player_.pitch;
    savedSlot_ = selected_;
}

void Game::stepPhysics(const PlayerInput& in, double dt) {
    PlayerInput step = in;
    step.jump = jumpQueued_ = jumpQueued_ || in.jump;
    accumulator_ += dt;
    while (accumulator_ >= kFixedStep) {
        prevPos_ = player_.pos;
        player_.step(world_, step, static_cast<float>(kFixedStep));
        accumulator_ -= kFixedStep;
        jumpQueued_ = false;
        step.jump = in.jump;
    }
}

void Game::applyActions(const FrameInput& in, const Vec3& eye) {
    if (!in.breakBlock && !in.placeBlock) return;
    const RayHit hit = raycastBlocks(world_, eye, player_.forward(), kReach);
    if (!hit.hit) return;
    if (in.breakBlock) {
        if (blockBreakable(world_.getBlock(hit.x, hit.y, hit.z))) world_.breakBlock(hit.x, hit.y, hit.z);
    } else {
        const int px = hit.x + hit.nx, py = hit.y + hit.ny, pz = hit.z + hit.nz;
        if (player_.overlapsBlock(px, py, pz)) return;
        if (!blockReplaceable(world_.getBlock(px, py, pz))) return;  // ar ou água
        world_.setBlock(px, py, pz, kHotbar[selected_]);
    }
}

// Só entre beginFrame() e endFrame(): envia e libera malhas da GPU.
void Game::updateChunks() {
    for (const auto& r : streamer_.remeshEdited()) renderer_.uploadChunkMesh(r.cx, r.cz, r.mesh);
    streamer_.update(player_.pos.x, player_.pos.z, cfg_.renderRadius);
    for (int64_t key : world_.takeUnloaded()) renderer_.freeChunkMesh(key);
    for (const auto& r : streamer_.takeMeshes(static_cast<size_t>(cfg_.uploadsPerFrame)))
        renderer_.uploadChunkMesh(r.cx, r.cz, r.mesh);
}

CameraParams Game::makeCamera(const Vec3& eye) const {
    CameraParams cam;
    cam.originX = chunkCoord(eye.x) * CHUNK_SIZE;
    cam.originZ = chunkCoord(eye.z) * CHUNK_SIZE;
    cam.position = eye - Vec3(static_cast<float>(cam.originX), 0.0f, static_cast<float>(cam.originZ));
    cam.fogEnd = static_cast<float>(cfg_.renderRadius * CHUNK_SIZE);
    const float aspect = renderer_.logicalWidth() / std::max(renderer_.logicalHeight(), 1.0f);
    cam.viewProj = perspectiveVk(1.2f, aspect, 0.1f, cam.fogEnd + 32.0f) *
                   lookAt(cam.position, cam.position + player_.forward(), Vec3(0, 1, 0));
    // Câmera submersa: névoa azul e curta (a superfície fica 1/8 abaixo do topo do bloco).
    if (world_.getBlock(blockCoord(eye.x), blockCoord(eye.y + 0.125f), blockCoord(eye.z)) == BLOCK_WATER) {
        cam.fogEnd = 24.0f;
        cam.fogStart = 0.0f;  // tom azul desde a câmera
        const float water[3] = {0.10f, 0.24f, 0.50f};
        std::copy(water, water + 3, cam.fogColor);
    }
    return cam;
}

void Game::buildUi() {
    ui_.clear();
    const float w = renderer_.logicalWidth(), h = renderer_.logicalHeight();

    // Mira
    const float cs = h * 0.022f, ct = std::max(2.0f, h * 0.004f);
    ui_.rect(w * 0.5f - cs - 1, h * 0.5f - ct * 0.5f - 1, cs * 2 + 2, ct + 2, uiColor(0, 0, 0, 110));
    ui_.rect(w * 0.5f - ct * 0.5f - 1, h * 0.5f - cs - 1, ct + 2, cs * 2 + 2, uiColor(0, 0, 0, 110));
    ui_.rect(w * 0.5f - cs, h * 0.5f - ct * 0.5f, cs * 2, ct, uiColor(255, 255, 255, 220));
    ui_.rect(w * 0.5f - ct * 0.5f, h * 0.5f - cs, ct, cs * 2, uiColor(255, 255, 255, 220));

    // Hotbar
    const HudLayout& hud = touch_.hud();
    const float s = hud.slot;
    ui_.rect(hud.hotbarX - 3, hud.hotbarY - 3, s * kHotbarSize + 6, s + 6, uiColor(0, 0, 0, 120));
    for (int i = 0; i < kHotbarSize; ++i) {
        const float x = hud.hotbarX + s * static_cast<float>(i);
        ui_.frame(x, hud.hotbarY, s, s, 2.0f, uiColor(90, 90, 90, 200));
        const float pad = s * 0.18f, texel = (s - 2 * pad) / kIconSize;
        for (int ty = 0; ty < kIconSize; ++ty)
            for (int tx = 0; tx < kIconSize; ++tx)
                ui_.rect(x + pad + texel * static_cast<float>(tx), hud.hotbarY + pad + texel * static_cast<float>(ty),
                         texel, texel, hotbarIcons_[static_cast<size_t>((i * kIconSize + ty) * kIconSize + tx)]);
    }
    ui_.frame(hud.hotbarX + s * static_cast<float>(selected_) - 2, hud.hotbarY - 2, s + 4, s + 4,
              std::max(3.0f, s * 0.07f), uiColor(255, 255, 255, 240));

    if (cfg_.touchUi) touch_.buildUi(ui_);
}

void Game::logStats(double realDt) {
    ++statsFrames_;
    statsTime_ += realDt;
    statsWorstFrame_ = std::max(statsWorstFrame_, realDt);
    if (statsTime_ < kStatsSeconds) return;
    const Vec3& p = player_.pos;
    LOGI("FPS %.1f (pior frame %.1f ms) | chunks %zu | desenhados %u | pos %.1f %.1f %.1f | %s",
         statsFrames_ / statsTime_, statsWorstFrame_ * 1000.0, world_.chunks().size(), renderer_.lastDrawnChunks(),
         p.x, p.y, p.z, biomeName(world_.terrain().biomeAt(blockCoord(p.x), blockCoord(p.z))));
    statsTime_ = statsWorstFrame_ = 0.0;
    statsFrames_ = 0;
}

void Game::frame(double now, FrameInput in) {
    if (!renderer_.beginFrame()) return;  // sem swapchain válido neste momento

    if (lastTime_ < 0) {  // primeiro frame ou volta de uma pausa
        lastTime_ = now - kFixedStep;
        statsTime_ = statsWorstFrame_ = 0.0;
        statsFrames_ = 0;
    }
    const double realDt = std::max(now - lastTime_, 0.0);
    lastTime_ = now;

    touch_.setScreen(renderer_.logicalWidth(), renderer_.logicalHeight(), kHotbarSize, cfg_.hudMaxUnit);
    if (cfg_.touchUi) touch_.poll(now, in);

    if (in.selectSlot >= 0) selected_ = std::min(in.selectSlot, kHotbarSize - 1);
    selected_ = ((selected_ + in.slotDelta) % kHotbarSize + kHotbarSize) % kHotbarSize;

    player_.applyLook(in.player.lookYaw, in.player.lookPitch);
    stepPhysics(in.player, std::min(realDt, kMaxFrameTime));
    // A física roda a 60 Hz; em telas de 90/120 Hz a câmera travaria entre passos.
    // Interpola entre os dois últimos estados (atraso máximo de 1 passo).
    const float alpha = static_cast<float>(accumulator_ / kFixedStep);
    const Vec3 eye = prevPos_ + (player_.pos - prevPos_) * alpha + Vec3(0, Player::kEyeHeight, 0);

    applyActions(in, eye);
    updateChunks();
    buildUi();
    renderer_.endFrame(makeCamera(eye), ui_.verts);
    logStats(realDt);

    if (lastSaveTime_ < 0) lastSaveTime_ = now;
    if (now - lastSaveTime_ >= kAutosaveSeconds) {
        saveIfDirty();
        lastSaveTime_ = now;
    }
}
