// Player: olhar, colisão, pulo automático, natação e raycast, em arenas montadas à mão
// (coordenadas negativas e cruzando bordas de chunk).
#include <algorithm>
#include <cmath>
#include <memory>

#include "core/player.h"
#include "core/terrain.h"
#include "core/world.h"
#include "test_util.h"

namespace {

constexpr float kDt = 1.0f / 60.0f;
constexpr float kPi = 3.14159265f;
constexpr float kGap = 0.001f;      // folga deixada entre a caixa e o bloco
constexpr float kFeet = 64 + kGap;  // pés sobre o chão das arenas secas (último bloco em y = 63)

// Chunks (-3..-1, -1..1): x em [-48, 0), z em [-16, 32). fn(x, y, z) devolve o bloco.
template <class Fn>
void buildArena(World& w, Fn fn) {
    for (int cz = -1; cz <= 1; ++cz)
        for (int cx = -3; cx <= -1; ++cx) {
            auto c = std::make_unique<Chunk>();
            c->cx = cx;
            c->cz = cz;
            for (int y = 0; y < CHUNK_HEIGHT; ++y)
                for (int z = 0; z < CHUNK_SIZE; ++z)
                    for (int x = 0; x < CHUNK_SIZE; ++x)
                        c->set(x, y, z, fn(cx * CHUNK_SIZE + x, y, cz * CHUNK_SIZE + z));
            w.insertChunk(std::move(c));
        }
}

Block flatFloor(int, int y, int) { return y < 64 ? BLOCK_STONE : BLOCK_AIR; }

// Água até SEA_LEVEL em z >= 0, com fundo sólido até y = bottom; margem em z < 0 com topo sólido em bankTop.
auto pool(int bankTop, int bottom = 10) {
    return [=](int, int y, int z) {
        if (y <= bottom || (z < 0 && y <= bankTop)) return BLOCK_STONE;
        return z >= 0 && y <= SEA_LEVEL ? BLOCK_WATER : BLOCK_AIR;
    };
}

Player playerAt(const Vec3& pos, float yaw = 0) {
    Player p;
    p.pos = pos;
    p.yaw = yaw;
    return p;
}

PlayerInput moving(float forward, float right = 0, bool jump = false) {
    PlayerInput in;
    in.moveZ = forward;
    in.moveX = right;
    in.jump = jump;
    return in;
}

// Extremos atingidos pelos pés e pela velocidade vertical ao longo dos passos.
struct Range {
    float minY = 1e9f, maxY = -1e9f, minVy = 1e9f, maxVy = -1e9f;
};

Range run(Player& p, const World& w, const PlayerInput& in, int steps) {
    Range r;
    for (int i = 0; i < steps; ++i) {
        p.step(w, in, kDt);
        r.minY = std::min(r.minY, p.pos.y);
        r.maxY = std::max(r.maxY, p.pos.y);
        r.minVy = std::min(r.minVy, p.vel.y);
        r.maxVy = std::max(r.maxVy, p.vel.y);
    }
    return r;
}

bool near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) < eps; }
bool near(const Vec3& a, const Vec3& b, float eps = 1e-3f) { return length(a - b) < eps; }

// ---------------------------------------------------------------- olhar

void testLook() {
    Player p;
    CHECK(near(p.forward(), Vec3(0, 0, -1)));
    p.applyLook(0.5f, 0.3f);
    CHECK(p.forward().x > 0 && p.forward().y > 0);  // yaw + = direita, pitch + = cima
    // Dar voltas mantém a direção e o yaw em [0, 2pi].
    const Vec3 before = p.forward();
    for (float turn : {-2 * kPi / 3, 2 * kPi / 3}) {
        for (int i = 0; i < 9; ++i) p.applyLook(turn, 0);
        CHECK(near(p.forward(), before));
        CHECK(p.yaw >= 0 && p.yaw <= 2 * kPi);
    }
    // O pitch para antes da vertical (o lookAt degenera nela).
    p.applyLook(0, 10);
    CHECK(p.forward().y > 0.99f && p.pitch < kPi / 2);
    p.applyLook(0, -20);
    CHECK(p.forward().y < -0.99f && p.pitch > -kPi / 2);
}

// ---------------------------------------------------------------- andar e colidir

void testWalkAndWalls() {
    // Sala de 12 x 14 com paredes de 2 blocos: interior em x [-26, -14), z [-2, 12).
    World w(1);
    buildArena(w, [](int x, int y, int z) {
        bool wall = x == -27 || x == -14 || z == -3 || z == 12;
        return y < 64 || (wall && y < 66) ? BLOCK_STONE : BLOCK_AIR;
    });
    const Vec3 start(-20.4f, kFeet, 5.7f);
    const float d = Player::kWalkSpeed * 0.5f;       // 30 passos
    const float r = Player::kHalfWidth + kGap;
    const struct { float yaw; Vec3 dir, atWall; } cases[] = {
        {0, Vec3(0, 0, -1), Vec3(start.x, kFeet, -2 + r)},
        {kPi / 2, Vec3(1, 0, 0), Vec3(-14 - r, kFeet, start.z)},
        {kPi, Vec3(0, 0, 1), Vec3(start.x, kFeet, 12 - r)},
        {3 * kPi / 2, Vec3(-1, 0, 0), Vec3(-26 + r, kFeet, start.z)},
    };
    for (const auto& c : cases) {
        // Mesma direção andando para a frente, de ré e de lado.
        const struct { float yawOffset, forward, right; } ways[] = {{0, 1, 0}, {kPi, -1, 0}, {-kPi / 2, 0, 1}};
        for (const auto& way : ways) {
            Player p = playerAt(start, c.yaw + way.yawOffset);
            run(p, w, PlayerInput(), 2);
            CHECK(p.onGround && near(p.pos, start, 1e-4f));
            const PlayerInput in = moving(way.forward, way.right);
            run(p, w, in, 30);
            CHECK(near(p.pos, start + c.dir * d));
            const Range range = run(p, w, in, 180);
            CHECK(near(p.pos, c.atWall, 1e-4f));
            CHECK(range.maxY < kFeet + 1e-4f);  // parede alta demais: nem tenta pular
            CHECK(p.onGround);
        }
    }
}

void testForwardMatchesMovement() {
    World w(1);
    buildArena(w, flatFloor);
    for (float yaw : {0.7f, 2.3f, 4.1f, 5.6f}) {
        Player p = playerAt(Vec3(-20.4f, kFeet, 5.7f), yaw);
        p.applyLook(0, 0.8f);  // olhar para cima não muda o passo
        run(p, w, PlayerInput(), 2);
        const Vec3 look = p.forward();
        const Vec3 flat = normalize(Vec3(look.x, 0, look.z));
        Vec3 from = p.pos;
        run(p, w, moving(1), 30);
        CHECK(near(p.pos - from, flat * (Player::kWalkSpeed * 0.5f)));
        from = p.pos;
        run(p, w, moving(0, 1), 30);
        CHECK(near(p.pos - from, cross(flat, Vec3(0, 1, 0)) * (Player::kWalkSpeed * 0.5f)));
        from = p.pos;
        run(p, w, moving(1, 1), 30);  // diagonal não é mais rápida
        CHECK(near(length(p.pos - from), Player::kWalkSpeed * 0.5f));
    }
}

void testFallAndJump() {
    World w(1);
    buildArena(w, [](int x, int y, int z) {
        bool ceiling = y == 66 && x < -32, wall = y < 68 && z < -12;
        return y < 64 || ceiling || wall ? BLOCK_STONE : BLOCK_AIR;
    });
    Player p = playerAt(Vec3(-20.4f, 70, -5.7f));
    run(p, w, PlayerInput(), 30);
    CHECK(!p.onGround);
    run(p, w, PlayerInput(), 60);
    CHECK(p.onGround && near(p.pos, Vec3(-20.4f, kFeet, -5.7f), 1e-4f));

    p.step(w, moving(0, 0, true), kDt);
    const Range jump = run(p, w, PlayerInput(), 60);
    CHECK(jump.maxY - kFeet > 1.05f && jump.maxY - kFeet < 1.5f);  // sobe 1 bloco, não 2
    CHECK(p.onGround && near(p.pos.y, kFeet, 1e-4f));

    // Caindo rente à parede, perto do topo dela: não pula no ar.
    p = playerAt(Vec3(-20.4f, 67.5f, -11.69f));
    const Range fall = run(p, w, moving(1), 60);
    CHECK(fall.maxVy <= 0 && p.onGround && near(p.pos.y, kFeet, 1e-4f));

    // Sob teto de 2 blocos a cabeça para no teto.
    p = playerAt(Vec3(-40.3f, kFeet, -5.7f));
    run(p, w, PlayerInput(), 2);
    CHECK(near(run(p, w, moving(0, 0, true), 10).maxY, 66 - Player::kHeight - kGap, 1e-4f));
}

// ---------------------------------------------------------------- pulo automático

void testStepOffCenter() {
    // Um bloco solto: sobe sempre que a caixa (e não só o centro) bater nele.
    World w(1);
    buildArena(w, [](int x, int y, int z) {
        return y < 64 || (x == -18 && y == 64 && z == 1) ? BLOCK_STONE : BLOCK_AIR;
    });
    const Vec3 center(-17.5f, kFeet, 1.5f);
    int stuck = 0;
    for (int dir = 0; dir < 4; ++dir) {
        Player p = playerAt(center, static_cast<float>(dir) * kPi / 2);
        const Vec3 fwd = p.forward(), side = cross(fwd, Vec3(0, 1, 0));
        for (float off = -0.79f; off < 0.8f; off += 0.0632f) {
            p = playerAt(center - fwd * 2.0f + side * off, p.yaw);
            const Range range = run(p, w, moving(1), 90);
            stuck += dot(p.pos - center, fwd) < 1.0f;
            CHECK(range.maxY > 65.0f);
        }
    }
    CHECK(stuck == 0);
}

void testStepAtAnyAngle() {
    World w(1);
    buildArena(w, [](int, int y, int z) { return y < 64 || (y == 64 && z < 0) ? BLOCK_STONE : BLOCK_AIR; });
    for (int deg = -85; deg <= 85; deg += 10) {
        Player p = playerAt(Vec3(-23.6f, kFeet, 0.5f), static_cast<float>(deg) * kPi / 180);
        run(p, w, moving(1), 200);
        CHECK(p.onGround && near(p.pos.y, kFeet + 1, 1e-4f) && p.pos.z < 0);
    }
    // Encostar de leve no direcional não dispara o pulo.
    Player p = playerAt(Vec3(-23.6f, kFeet, 0.31f));
    CHECK(run(p, w, moving(0.08f), 60).maxY < kFeet + 1e-4f);
    CHECK(near(p.pos.z, Player::kHalfWidth + kGap, 1e-4f));
}

void testNoJumpUnderLowCeiling() {
    // Túnel de 2 de altura dando num degrau a céu aberto: o pulo bateria a cabeça para sempre.
    World w(1);
    buildArena(w, [](int, int y, int z) {
        return y < 64 || (z < 0 ? y == 64 : y == 66) ? BLOCK_STONE : BLOCK_AIR;
    });
    for (float yaw : {0.0f, 0.6f}) {
        Player p = playerAt(Vec3(-23.6f, kFeet, 1.4f), yaw);
        const Range range = run(p, w, moving(1), 300);
        CHECK(range.maxVy <= 0 && range.maxY < kFeet + 1e-4f);
        CHECK(near(p.pos.z, Player::kHalfWidth + kGap, 1e-4f));
    }
}

// ---------------------------------------------------------------- água

void testSwimming() {
    World w(1);
    buildArena(w, pool(SEA_LEVEL));
    Player p = playerAt(Vec3(-20.4f, 40, 9.3f));
    const Range sink = run(p, w, PlayerInput(), 120);
    CHECK(p.inWater);
    CHECK(near(p.vel.y, -Player::kSinkSpeed, 0.01f) && sink.minVy >= -Player::kSinkSpeed - 1e-3f);
    const float y0 = p.pos.y;
    const Range rise = run(p, w, moving(0, 0, true), 60);
    CHECK(p.pos.y > y0 + 2.5f && near(rise.maxVy, Player::kSwimMaxUp));
    const Vec3 from = p.pos;
    run(p, w, moving(1), 60);
    CHECK(from.z - p.pos.z > 0.9f * Player::kSwimSpeed && from.z - p.pos.z <= Player::kSwimSpeed);
}

void testFallIntoWaterHoldingJump() {
    World w(1);
    buildArena(w, pool(SEA_LEVEL));
    const float surface = SEA_LEVEL + 1;
    Player p = playerAt(Vec3(-20.4f, surface + 10, 9.3f));
    const Range range = run(p, w, moving(0, 0, true), 240);
    CHECK(range.minVy < -20);              // chegou à água em queda livre
    CHECK(range.minY > surface - 6);       // sem o arrasto afundava ~13
    CHECK(p.pos.y > surface - 1);          // e já voltou à superfície
}

void testClimbBank() {
    for (int bankTop : {SEA_LEVEL, SEA_LEVEL + 1}) {
        World w(1);
        buildArena(w, pool(bankTop));
        for (float depth : {0.6f, 1.3f, 3.1f})
            for (float z : {0.4f, 1.9f})
                for (float yaw : {0.0f, -0.5f, 1.0f}) {
                    Player p = playerAt(Vec3(-23.6f, SEA_LEVEL + 1 - depth, z), yaw);
                    run(p, w, moving(1, 0, true), 180);
                    run(p, w, PlayerInput(), 60);
                    CHECK(p.pos.z < 0 && !p.inWater);
                    CHECK(p.onGround && near(p.pos.y, bankTop + 1 + kGap, 1e-4f));
                }
    }
    // Água de 1 bloco de fundura: partindo do chão, também alcança 1 bloco acima dela.
    World w(1);
    buildArena(w, pool(SEA_LEVEL + 1, SEA_LEVEL - 1));
    Player p = playerAt(Vec3(-23.6f, SEA_LEVEL + kGap, 1.9f));
    run(p, w, moving(1, 0, true), 120);
    CHECK(p.pos.z < 0 && p.pos.y >= SEA_LEVEL + 2);
}

void testSubmergedLedge() {
    // Degrau no fundo: sobe nadando, sem o impulso de saída.
    World w(1);
    buildArena(w, [](int, int y, int z) {
        if (y <= 10 || (z < 0 && y <= 30)) return BLOCK_STONE;
        return y <= SEA_LEVEL ? BLOCK_WATER : BLOCK_AIR;
    });
    Player p = playerAt(Vec3(-23.6f, 29.5f, 0.4f));
    const Range range = run(p, w, moving(1, 0, true), 90);
    CHECK(range.maxVy <= Player::kSwimMaxUp && p.pos.z < 0);
}

void testCliffInWater() {
    World w(1);
    buildArena(w, pool(SEA_LEVEL + 11));
    for (float yaw : {0.0f, 0.7f}) {
        Player p = playerAt(Vec3(-35.6f, SEA_LEVEL + 0.3f, 0.9f), yaw);
        const Range range = run(p, w, moving(1, 0, true), 600);
        CHECK(near(p.pos.z, Player::kHalfWidth + kGap, 1e-4f));
        CHECK(range.maxVy <= Player::kSwimMaxUp);  // nenhum impulso de saída
        CHECK(range.maxY < SEA_LEVEL + 1);
    }
    // A inércia ainda encosta na falésia quando o jogador já nada para longe dela.
    Player p = playerAt(Vec3(-35.6f, SEA_LEVEL + 0.3f, 0.31f));
    p.vel.z = -Player::kSwimSpeed;
    p.step(w, moving(-1, 0, true), kDt);
    CHECK(near(p.pos.z, Player::kHalfWidth + kGap, 1e-4f));  // bateu mesmo
    CHECK(p.vel.y <= Player::kSwimMaxUp);
}

// ---------------------------------------------------------------- chunks ausentes

void testMissingChunks() {
    World empty(1);
    Player p = playerAt(Vec3(-20.4f, 47.3f, 5.7f), 0.4f);
    p.vel = Vec3(1, -9, 2);
    run(p, empty, moving(1, 0.5f, true), 60);
    CHECK(p.pos.x == -20.4f && p.pos.y == 47.3f && p.pos.z == 5.7f);
    CHECK(length(p.vel) == 0);

    // Basta um canto da caixa sobre chunk ausente (a arena cobre x [-48, 0), z [-16, 32)).
    World w(1);
    buildArena(w, flatFloor);
    for (const Vec3& at : {Vec3(-0.2f, 70, 5.7f), Vec3(-47.8f, 70, 5.7f), Vec3(-20.4f, 70, -15.8f),
                           Vec3(-20.4f, 70, 31.8f)}) {
        p = playerAt(at);
        run(p, w, PlayerInput(), 10);
        CHECK(p.pos.y == 70);
    }
    p = playerAt(Vec3(-0.4f, 70, 31.6f));  // inteira dentro: cai
    run(p, w, PlayerInput(), 10);
    CHECK(p.pos.y < 70);

    // Andando, chunk ausente é parede: para na borda e dá para voltar.
    p = playerAt(Vec3(-2.5f, kFeet, 5.7f), kPi / 2);
    const Range range = run(p, w, moving(1), 90);
    CHECK(near(p.pos.x, -Player::kHalfWidth - kGap, 1e-4f) && range.maxY < kFeet + 1e-4f);
    run(p, w, moving(-1), 30);
    CHECK(near(p.pos.x, -Player::kHalfWidth - kGap - Player::kWalkSpeed * 0.5f));
}

// ---------------------------------------------------------------- raycast

void testRaycastFaces() {
    World w(1);
    buildArena(w, [](int x, int y, int z) { return x == -5 && y == 67 && z == -9 ? BLOCK_STONE : BLOCK_AIR; });
    const Vec3 center(-4.5f, 67.5f, -8.5f);
    const int dirs[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const auto& d : dirs) {
        const Vec3 dir(static_cast<float>(d[0]), static_cast<float>(d[1]), static_cast<float>(d[2]));
        // Fora do eixo do bloco nas duas direções perpendiculares; a face fica a 2.2 da origem.
        const Vec3 off(d[0] ? 0 : 0.2f, d[1] ? 0 : -0.3f, d[2] ? 0 : 0.4f);
        const Vec3 origin = center + off - dir * 2.7f;
        const RayHit r = raycastBlocks(w, origin, dir, 2.21f);
        CHECK(r.hit && r.x == -5 && r.y == 67 && r.z == -9);
        CHECK(r.nx == -d[0] && r.ny == -d[1] && r.nz == -d[2]);
        CHECK(!raycastBlocks(w, origin, dir, 2.19f).hit);
        CHECK(!raycastBlocks(w, origin, dir * -1.0f, 8).hit);
    }
}

void testRaycastOblique() {
    World w(1);
    buildArena(w, pool(SEA_LEVEL + 11));
    // Atravessa a água e acerta o fundo (último bloco em y = 10) onde a reta cruza y = 11.
    const Vec3 origin(-20.3f, 47.3f, 3.4f);
    const Vec3 dir = normalize(Vec3(-0.31f, -1.0f, 0.47f));
    const Vec3 at = origin + dir * ((11 - origin.y) / dir.y);
    RayHit r = raycastBlocks(w, origin, dir, 64);
    CHECK(r.hit && r.y == 10);
    CHECK(r.x == static_cast<int>(std::floor(at.x)) && r.z == static_cast<int>(std::floor(at.z)));
    CHECK(r.nx == 0 && r.ny == 1 && r.nz == 0);
    // Falésia em z < 0, de raspão: a face atingida é +Z apesar de o raio andar mais em x.
    r = raycastBlocks(w, origin, normalize(Vec3(1.0f, 0.1f, -0.8f)), 64);
    CHECK(r.hit && r.z == -1 && r.x == -17 && r.y == 47);
    CHECK(r.nx == 0 && r.ny == 0 && r.nz == 1);
}

}  // namespace

void runPlayerTests() {
    testLook();
    testWalkAndWalls();
    testForwardMatchesMovement();
    testFallAndJump();
    testStepOffCenter();
    testStepAtAnyAngle();
    testNoJumpUnderLowCeiling();
    testSwimming();
    testFallIntoWaterHoldingJump();
    testClimbBank();
    testSubmergedLedge();
    testCliffInWater();
    testMissingChunks();
    testRaycastFaces();
    testRaycastOblique();
}
