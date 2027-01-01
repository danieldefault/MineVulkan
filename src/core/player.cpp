#include "player.h"

#include <algorithm>
#include <cmath>

#include "world.h"

namespace {
constexpr float kEps = 0.001f;
constexpr float kPitchLimit = 1.55f;
float& comp(Vec3& v, int a) { return a == 0 ? v.x : (a == 1 ? v.y : v.z); }
int cell(float v) { return static_cast<int>(std::floor(v)); }
}  // namespace

void Player::applyLook(float dYaw, float dPitch) {
    yaw += dYaw;
    pitch = std::clamp(pitch + dPitch, -kPitchLimit, kPitchLimit);
    const float twoPi = 6.2831853f;
    if (yaw > twoPi) yaw -= twoPi;
    if (yaw < 0) yaw += twoPi;
}

Vec3 Player::forward() const {
    float cp = std::cos(pitch);
    return {std::sin(yaw) * cp, std::sin(pitch), -std::cos(yaw) * cp};
}

bool Player::overlapsBlock(int x, int y, int z) const {
    return pos.x + kHalfWidth > x && pos.x - kHalfWidth < x + 1 &&
           pos.y + kHeight > y && pos.y < y + 1 &&
           pos.z + kHalfWidth > z && pos.z - kHalfWidth < z + 1;
}

bool Player::moveAxis(const World& world, int axis, float delta) {
    if (delta == 0.0f) return false;
    comp(pos, axis) += delta;
    int x0 = cell(pos.x - kHalfWidth), x1 = cell(pos.x + kHalfWidth);
    int y0 = cell(pos.y), y1 = cell(pos.y + kHeight);
    int z0 = cell(pos.z - kHalfWidth), z1 = cell(pos.z + kHalfWidth);
    bool hit = false;
    for (int y = y0; y <= y1; ++y)
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) {
                if (!world.isSolidForPhysics(x, y, z) || !overlapsBlock(x, y, z)) continue;
                hit = true;
                int b = axis == 0 ? x : (axis == 1 ? y : z);
                float ext = axis == 1 ? 0.0f : kHalfWidth;
                if (axis == 1) {
                    if (delta > 0) pos.y = static_cast<float>(b) - kHeight - kEps;
                    else pos.y = static_cast<float>(b + 1) + kEps;
                } else {
                    if (delta > 0) comp(pos, axis) = static_cast<float>(b) - ext - kEps;
                    else comp(pos, axis) = static_cast<float>(b + 1) + ext + kEps;
                }
            }
    if (hit) comp(vel, axis) = 0.0f;
    return hit;
}

bool Player::canClimb(const World& world, float dx, float dz) const {
    // No chão os pés estão em altura inteira: 1.6 alcança um degrau de 1 bloco. Boiando (pés
    // ~0.4 abaixo da superfície), alcança um topo 1 bloco acima da água.
    constexpr float kReach = 1.6f, kProbe = 0.05f;
    Player up = *this;
    up.moveAxis(world, 1, std::floor(pos.y + kReach) + kEps - pos.y);  // um teto pode parar antes
    Player alongX = up, alongZ = up;
    return (dx != 0.0f && !alongX.moveAxis(world, 0, std::copysign(kProbe, dx))) ||
           (dz != 0.0f && !alongZ.moveAxis(world, 2, std::copysign(kProbe, dz)));
}

void Player::step(const World& world, const PlayerInput& in, float dt) {
    // Chunk ausente conta como sólido: mover-se dentro dele ejetaria o jogador.
    for (float x : {pos.x - kHalfWidth, pos.x + kHalfWidth})
        for (float z : {pos.z - kHalfWidth, pos.z + kHalfWidth})
            if (!world.getChunk(floorDiv(cell(x), CHUNK_SIZE), floorDiv(cell(z), CHUNK_SIZE))) {
                vel = Vec3();
                return;
            }

    // Direção de movimento no plano XZ, relativa ao yaw.
    float fx = std::sin(yaw), fz = -std::cos(yaw);
    float rx = std::cos(yaw), rz = std::sin(yaw);
    float wx = fx * in.moveZ + rx * in.moveX;
    float wz = fz * in.moveZ + rz * in.moveX;
    float len = std::sqrt(wx * wx + wz * wz);
    if (len > 1.0f) { wx /= len; wz /= len; }

    // Na água se a altura da cintura estiver submersa.
    inWater = world.getBlock(cell(pos.x), cell(pos.y + 0.4f), cell(pos.z)) == BLOCK_WATER;

    float control = inWater ? 0.25f : (onGround ? 1.0f : 0.12f);
    float speed = inWater ? kSwimSpeed : kWalkSpeed;
    vel.x += (wx * speed - vel.x) * control;
    vel.z += (wz * speed - vel.z) * control;

    if (inWater) {
        // Arrasto forte: a velocidade vertical tende a -kSinkSpeed. Nadando para cima ele só
        // freia a queda; um impulso acima de kSwimMaxUp (sair pela margem) perde força pela gravidade.
        if (!in.jump || vel.y < -kSinkSpeed) vel.y += (-kSinkSpeed - vel.y) * std::min(1.0f, 4.0f * dt);
        if (in.jump && vel.y <= kSwimMaxUp) vel.y = std::min(vel.y + kSwimUpAccel * dt, kSwimMaxUp);
        else if (in.jump) vel.y -= kGravity * dt;
    } else {
        if (in.jump && onGround) vel.y = kJumpSpeed;
        vel.y = std::max(vel.y - kGravity * dt, -kMaxFall);
    }

    bool wasOnGround = onGround;
    onGround = false;
    float dx = vel.x * dt, dy = vel.y * dt, dz = vel.z * dt;
    bool hitX = moveAxis(world, 0, dx);
    bool hitZ = moveAxis(world, 2, dz);
    if (moveAxis(world, 1, dy) && dy < 0) onGround = true;

    // Pulo automático (essencial no touch): sobe um degrau andando no chão ou, nadando na
    // superfície, a margem até 1 bloco acima da água.
    bool headOut = world.getBlock(cell(pos.x), cell(pos.y + 1.5f), cell(pos.z)) != BLOCK_WATER;
    bool leavingWater = inWater && headOut;
    if ((hitX || hitZ) && len > 0.1f && (wasOnGround || leavingWater) &&
        canClimb(world, hitX ? dx : 0.0f, hitZ ? dz : 0.0f))
        vel.y = std::max(vel.y, leavingWater ? kWaterExitSpeed : kJumpSpeed);
}

RayHit raycastBlocks(const World& world, const Vec3& origin, const Vec3& dir, float maxDist) {
    RayHit r;
    int x = cell(origin.x), y = cell(origin.y), z = cell(origin.z);
    int sx = dir.x > 0 ? 1 : -1, sy = dir.y > 0 ? 1 : -1, sz = dir.z > 0 ? 1 : -1;
    auto inv = [](float d) { return d != 0.0f ? std::fabs(1.0f / d) : 1e30f; };
    float tdx = inv(dir.x), tdy = inv(dir.y), tdz = inv(dir.z);
    auto firstT = [](float o, float d, int cell) {
        if (d > 0) return (static_cast<float>(cell + 1) - o) / d;
        if (d < 0) return (o - static_cast<float>(cell)) / -d;
        return 1e30f;
    };
    float tmx = firstT(origin.x, dir.x, x), tmy = firstT(origin.y, dir.y, y), tmz = firstT(origin.z, dir.z, z);
    int nx = 0, ny = 0, nz = 0;
    float t = 0;
    while (t <= maxDist) {
        if (blockSolid(world.getBlock(x, y, z))) {
            r.hit = true;
            r.x = x; r.y = y; r.z = z;
            r.nx = nx; r.ny = ny; r.nz = nz;
            return r;
        }
        if (tmx < tmy && tmx < tmz) { x += sx; t = tmx; tmx += tdx; nx = -sx; ny = 0; nz = 0; }
        else if (tmy < tmz) { y += sy; t = tmy; tmy += tdy; nx = 0; ny = -sy; nz = 0; }
        else { z += sz; t = tmz; tmz += tdz; nx = 0; ny = 0; nz = -sz; }
    }
    return r;
}
