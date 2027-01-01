// Matemática de câmera e culling (math.h) e conteúdo das texturas e mips.
#include <cmath>
#include <random>

#include "core/block.h"
#include "core/math.h"
#include "core/texture_gen.h"
#include "test_util.h"

namespace {

constexpr float kNear = 0.1f, kFar = 160.0f, kAspect = 2.0f;

struct Clip {
    float x, y, z, w;
    bool inside() const { return w > 0 && std::fabs(x) <= w && std::fabs(y) <= w && z >= 0 && z <= w; }
};

Clip transform(const Mat4& m, const Vec3& p) {
    auto row = [&](int r) { return m.m[r] * p.x + m.m[4 + r] * p.y + m.m[8 + r] * p.z + m.m[12 + r]; };
    return {row(0), row(1), row(2), row(3)};
}

bool near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }

Mat4 camera(const Vec3& eye, const Vec3& dir) {
    return perspectiveVk(1.2f, kAspect, kNear, kFar) * lookAt(eye, eye + dir, Vec3(0, 1, 0));
}

void testPerspective() {
    const Mat4 p = perspectiveVk(1.2f, kAspect, kNear, kFar);
    // A câmera olha para -Z; a profundidade vai de 0 (perto) a 1 (longe).
    Clip n = transform(p, Vec3(0, 0, -kNear)), f = transform(p, Vec3(0, 0, -kFar));
    CHECK(near(n.z / n.w, 0.0f, 1e-4f));
    CHECK(near(f.z / f.w, 1.0f, 1e-4f));
    // A borda superior do campo de visão cai em y = -1 (Y do Vulkan aponta para baixo), a direita em x = +1.
    const float top = std::tan(0.6f) * 10.0f;
    Clip t = transform(p, Vec3(0, top, -10)), r = transform(p, Vec3(top * kAspect, 0, -10));
    CHECK(near(t.y / t.w, -1.0f, 1e-4f));
    CHECK(near(r.x / r.w, 1.0f, 1e-4f));
}

void testLookAt() {
    const Vec3 eye(-37.25f, 61.5f, 12.75f);
    const Vec3 dir = normalize(Vec3(0.6f, -0.35f, -0.8f));
    const Mat4 view = lookAt(eye, eye + dir, Vec3(0, 1, 0));
    Clip o = transform(view, eye), ahead = transform(view, eye + dir * 7.0f);
    CHECK(near(o.x, 0, 1e-4f) && near(o.y, 0, 1e-4f) && near(o.z, 0, 1e-4f));
    CHECK(near(ahead.x, 0, 1e-4f) && near(ahead.y, 0, 1e-4f) && near(ahead.z, -7.0f, 1e-4f));

    const Mat4 vp = camera(eye, dir);
    const Vec3 mid = eye + dir * 20.0f, right = normalize(cross(dir, Vec3(0, 1, 0)));
    Clip c = transform(vp, mid);
    CHECK(c.inside() && near(c.x, 0, 1e-3f) && near(c.y, 0, 1e-3f));
    CHECK(transform(vp, mid + Vec3(0, 3, 0)).y < -1.0f);  // acima na cena = y de clip negativo
    CHECK(transform(vp, mid + right * 3.0f).x > 1.0f);
}

void testFrustum() {
    const Vec3 eye(-5.5f, 70.25f, 9.0f);
    std::mt19937 rng(77);
    auto rnd = [&](float lo, float hi) { return lo + (hi - lo) * static_cast<float>(rng() % 65536) / 65536.0f; };
    int visible = 0;
    for (int d = 0; d < 24; ++d) {
        const float yaw = 0.26f + 0.2618f * static_cast<float>(d), pitch = rnd(-1.3f, 1.3f);
        const Vec3 dir(std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
        const Mat4 vp = camera(eye, dir);
        const Frustum fr = Frustum::fromMatrix(vp);
        // Um ponto na tela nunca pode ter a sua caixa descartada.
        for (int i = 0; i < 400; ++i) {
            const Vec3 p = eye + Vec3(rnd(-90, 90), rnd(-60, 60), rnd(-90, 90));
            if (!transform(vp, p).inside()) continue;
            ++visible;
            CHECK(fr.aabbVisible(p - Vec3(rnd(0, 16), rnd(0, 40), rnd(0, 16)), p + Vec3(rnd(0, 16), rnd(0, 40), rnd(0, 16))));
        }
        // Caixas inteiramente fora de cada um dos planos.
        const Vec3 right = normalize(cross(dir, Vec3(0, 1, 0))), up = cross(right, dir), half(2, 2, 2);
        auto boxVisible = [&](const Vec3& c) { return fr.aabbVisible(c - half, c + half); };
        CHECK(boxVisible(eye + dir * 30.0f));
        CHECK(!boxVisible(eye - dir * 10.0f));
        const Vec3 tooNear = eye + dir * (kNear * 0.7f);
        CHECK(!fr.aabbVisible(tooNear, tooNear));
        CHECK(!boxVisible(eye + dir * (kFar + 10.0f)));
        CHECK(boxVisible(eye + dir * (kFar - 10.0f)));
        for (float s : {-1.0f, 1.0f}) {
            CHECK(!boxVisible(eye + dir * 20.0f + right * (s * 45.0f)));
            CHECK(!boxVisible(eye + dir * 20.0f + up * (s * 28.0f)));
        }
    }
    CHECK(visible > 300);  // a amostragem precisa mesmo cobrir o volume de visão
}

// A distância decide se o chunk está todo além da névoa: errar para mais some com chunk visível.
void testAabbDistance() {
    const Vec3 mn(-32, 10, 48), mx(-16, 50, 64);
    CHECK(aabbDistance2(Vec3(-20, 30, 60), mn, mx) == 0.0f);  // dentro
    CHECK(aabbDistance2(Vec3(-16, 50, 64), mn, mx) == 0.0f);  // no canto
    CHECK(aabbDistance2(Vec3(-35, 30, 50), mn, mx) == 9.0f);  // de frente para cada face
    CHECK(aabbDistance2(Vec3(-12, 30, 50), mn, mx) == 16.0f);
    CHECK(aabbDistance2(Vec3(-20, 5, 50), mn, mx) == 25.0f);
    CHECK(aabbDistance2(Vec3(-20, 56, 50), mn, mx) == 36.0f);
    CHECK(aabbDistance2(Vec3(-20, 30, 41), mn, mx) == 49.0f);
    CHECK(aabbDistance2(Vec3(-20, 30, 72), mn, mx) == 64.0f);
    CHECK(aabbDistance2(Vec3(-14, 53, 42), mn, mx) == 4.0f + 9.0f + 36.0f);  // canto: soma os três eixos
}

void testMips() {
    // Camada 0: cor sólida translúcida; camada 1: gradiente horizontal no R, vertical no G e sólido no B.
    constexpr int kTexels = kTileSize * kTileSize;
    const uint32_t solid = 0xA5C4602Cu;
    std::vector<uint32_t> level0(2 * kTexels, solid);
    for (uint32_t y = 0; y < kTileSize; ++y)
        for (uint32_t x = 0; x < kTileSize; ++x)
            level0[kTexels + y * kTileSize + x] = (x * 16) | ((y * 8) << 8) | (200u << 16) | (255u << 24);
    const MipChain mc = buildMipChain(level0, 2);
    CHECK(mc.levels == 5 && mc.data.size() == 5);
    CHECK(mc.data[0] == level0);
    for (int l = 1; l < mc.levels; ++l) {
        const uint32_t size = static_cast<uint32_t>(kTileSize) >> l, step = 1u << l;
        const auto& d = mc.data[l];
        CHECK(d.size() == size_t{2} * size * size);
        if (d.size() != size_t{2} * size * size) continue;
        for (uint32_t y = 0; y < size; ++y)
            for (uint32_t x = 0; x < size; ++x) {
                CHECK(d[y * size + x] == solid);
                // Média dos texels [x*step, (x+1)*step): centro do bloco no gradiente linear.
                const uint32_t r = (x * step * 2 + step - 1) * 8, g = (y * step * 2 + step - 1) * 4;
                CHECK(d[size * size + y * size + x] == (r | (g << 8) | (200u << 16) | (255u << 24)));
            }
    }
}

void testBlockTextures() {
    const auto tex = generateBlockTextures();
    constexpr size_t kTexels = kTileSize * kTileSize;
    CHECK(tex.size() == TILE_COUNT * kTexels);
    const MipChain mc = buildMipChain(tex, TILE_COUNT);
    CHECK(mc.levels == 5);
    // Só a água é translúcida, com o mesmo alpha de perto (nível 0) e de longe (último mip).
    const uint32_t waterAlpha = tex[TILE_WATER * kTexels] >> 24;
    CHECK(waterAlpha > 0 && waterAlpha < 255);
    for (const auto& level : mc.data) {
        const size_t perLayer = level.size() / TILE_COUNT;
        for (size_t i = 0; i < level.size(); ++i)
            CHECK(level[i] >> 24 == (i / perLayer == TILE_WATER ? waterAlpha : 255u));
    }
}

}  // namespace

void runRenderMathTests() {
    testPerspective();
    testLookAt();
    testFrustum();
    testAabbDistance();
    testMips();
    testBlockTextures();
}
