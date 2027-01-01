#pragma once
#include "math.h"

class World;

struct PlayerInput {
    float moveX = 0;    // strafe [-1, 1] (direita +)
    float moveZ = 0;    // frente [-1, 1] (frente +)
    float lookYaw = 0;    // delta em radianos
    float lookPitch = 0;  // delta em radianos (cima +)
    bool jump = false;
};

class Player {
public:
    static constexpr float kHalfWidth = 0.3f;
    static constexpr float kHeight = 1.8f;
    static constexpr float kEyeHeight = 1.62f;
    static constexpr float kWalkSpeed = 4.3f;
    static constexpr float kJumpSpeed = 8.4f;
    static constexpr float kGravity = 28.0f;
    static constexpr float kMaxFall = 30.0f;
    // Na água: afunda devagar, pulo = nadar para cima, movimento mais lento.
    static constexpr float kSwimSpeed = 2.2f;
    static constexpr float kSwimUpAccel = 22.0f;
    static constexpr float kSwimMaxUp = 3.2f;
    static constexpr float kSinkSpeed = 2.0f;
    // Sair pela margem: da linha d'água (pés ~0.4 abaixo da superfície) até o topo de um
    // bloco acima dela são ~1.6 blocos: v = sqrt(2 * 28 * 1.6) ≈ 9.5.
    static constexpr float kWaterExitSpeed = 10.0f;

    Vec3 pos;  // centro dos pés
    Vec3 vel;
    float yaw = 0;    // 0 = olhando para -Z
    float pitch = 0;
    bool onGround = false;
    bool inWater = false;  // corpo na água (atualizado em step)

    void applyLook(float dYaw, float dPitch);
    // Passo fixo. Parado enquanto faltar algum chunk sob a caixa do jogador.
    void step(const World& world, const PlayerInput& in, float dt);

    Vec3 eye() const { return {pos.x, pos.y + kEyeHeight, pos.z}; }
    Vec3 forward() const;
    bool overlapsBlock(int x, int y, int z) const;

private:
    bool moveAxis(const World& world, int axis, float delta);  // true se colidiu
    // Subindo um degrau, a caixa fica livre para o lado de dx ou de dz? (0 = eixo não testado)
    bool canClimb(const World& world, float dx, float dz) const;
};

struct RayHit {
    bool hit = false;
    int x = 0, y = 0, z = 0;     // bloco atingido
    int nx = 0, ny = 0, nz = 0;  // normal da face atingida (onde colocar bloco)
};

RayHit raycastBlocks(const World& world, const Vec3& origin, const Vec3& dir, float maxDist);
