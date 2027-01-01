#pragma once
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "core/chunk_streamer.h"
#include "core/game_input.h"
#include "core/player.h"
#include "core/save.h"
#include "core/touch_controls.h"
#include "core/ui.h"
#include "core/world.h"
#include "render/renderer.h"

struct GameConfig {
    uint32_t seed = 1337;
    int renderRadius = 8;     // em chunks
    int uploadsPerFrame = 8;  // malhas enviadas à GPU por frame
    bool touchUi = false;     // desenha joystick/pulo
    float hudMaxUnit = std::numeric_limits<float>::infinity();  // px; ver TouchControls::setScreen
    int spawnX = 8, spawnZ = 8;  // coluna inicial do jogador (mundo novo)
    float spawnYaw = 0.6f, spawnPitch = -0.25f;  // direção inicial da câmera (rad, mundo novo)
    std::string savePath;     // vazio = não carrega nem salva
};

// Liga mundo, jogador e renderer. Independente de plataforma.
class Game {
public:
    // Carrega o save de cfg.savePath, se houver (a seed salva prevalece sobre cfg.seed).
    Game(Renderer& renderer, const GameConfig& cfg);

    // Chamar sempre que uma surface for anexada ao renderer.
    void onRendererReady();
    void frame(double now, FrameInput in);

    // Grava se algo mudou desde o último save. O jogo já salva sozinho a cada
    // kAutosaveSeconds; a plataforma chama ao ir para segundo plano e ao encerrar.
    void saveIfDirty();
    // Perda de foco/janela: solta toques e entradas pendentes.
    void cancelInput();

    TouchControls& touch() { return touch_; }

private:
    struct LoadedState {
        SaveData data;
        bool restored = false;     // data veio de um save
        bool saveEnabled = false;  // false se não há caminho ou se o arquivo não deve ser sobrescrito
    };
    static LoadedState loadState(const GameConfig& cfg);
    Game(Renderer& renderer, const GameConfig& cfg, LoadedState state);

    void stepPhysics(const PlayerInput& in, double dt);
    void applyActions(const FrameInput& in, const Vec3& eye);
    void updateChunks();
    CameraParams makeCamera(const Vec3& eye) const;
    void buildUi();
    void logStats(double realDt);

    Renderer& renderer_;
    GameConfig cfg_;
    World world_;
    ChunkStreamer streamer_;  // depois de world_: é destruído antes dele
    Player player_;
    Vec3 prevPos_;  // posição antes do último passo de física (para interpolar a câmera)
    TouchControls touch_;
    UiBuilder ui_;
    std::vector<uint32_t> hotbarIcons_;  // kHotbarSize ícones de 8x8 (mip 1 da textura)
    int selected_ = 0;
    bool texturesUploaded_ = false;
    bool jumpQueued_ = false;  // pulo tocado entre dois passos de física
    double lastTime_ = -1.0;   // < 0: o próximo frame recomeça a contagem de tempo
    double accumulator_ = 0.0;

    bool saveEnabled_ = false;
    uint64_t savedRevision_ = 0;
    Vec3 savedPos_;
    float savedYaw_ = 0, savedPitch_ = 0;
    int savedSlot_ = 0;
    double lastSaveTime_ = -1.0;

    double statsTime_ = 0.0, statsWorstFrame_ = 0.0;
    int statsFrames_ = 0;
};
