// Controles touch: layout da HUD, papéis dos dedos, toques pendentes e cancelamento.
#include <algorithm>
#include <cmath>

#include "core/touch_controls.h"
#include "test_util.h"

namespace {

constexpr int kSlots = 10;
constexpr float kW = 2400, kH = 1080;            // telefone 20:9 em paisagem
constexpr float kLookX = 1510, kLookY = 430;     // área livre, fora de qualquer controle

TouchControls phone() {
    TouchControls tc;
    tc.setScreen(kW, kH, kSlots);
    return tc;
}

FrameInput poll(TouchControls& tc, double t) {
    FrameInput in;
    tc.poll(t, in);
    return in;
}

FrameInput tap(TouchControls& tc, float x, float y) {
    tc.onDown(4, x, y, 10.0);
    tc.onUp(4, 10.08);
    return poll(tc, 10.1);
}

bool idle(const FrameInput& in) {
    return !in.breakBlock && !in.placeBlock && in.selectSlot == -1 && !in.player.jump && in.player.moveX == 0 &&
           in.player.moveZ == 0 && in.player.lookYaw == 0 && in.player.lookPitch == 0;
}

bool near(float a, float b) { return std::fabs(a - b) < 1e-3f; }

size_t uiVerts(const TouchControls& tc) {
    UiBuilder ui;
    tc.buildUi(ui);
    return ui.verts.size();
}

float distToHotbar(const HudLayout& l, float x, float y) {
    const float dx = std::max({l.hotbarX - x, 0.0f, x - (l.hotbarX + l.slot * kSlots)});
    const float dy = std::max({l.hotbarY - y, 0.0f, y - (l.hotbarY + l.slot)});
    return std::hypot(dx, dy);
}

// Nenhuma proporção de tela pode sobrepor controles ou jogá-los para fora.
void testLayoutSweep() {
    bool inside = true, apart = true, slotsWork = true, jumpWorks = true, stickWorks = true, centerFree = true;
    for (float h : {480.0f, 1080.0f, 1812.0f}) {
        for (float maxUnit : {INFINITY, 1120.0f, 390.0f}) {
            for (int step = 0; step <= 52; ++step) {
                const float w = h * (0.40f + 0.05f * static_cast<float>(step));  // 0,40 a 3,00
                TouchControls tc;
                tc.setScreen(w, h, kSlots, maxUnit);
                const HudLayout& l = tc.hud();
                inside &= l.stickX - l.stickR > 0 && l.stickY + l.stickR < h && l.jumpX + l.jumpR < w &&
                          l.jumpY + l.jumpR < h && l.hotbarX > 0 && l.hotbarY + l.slot <= h;
                apart &= std::hypot(l.jumpX - l.stickX, l.jumpY - l.stickY) > l.jumpR + l.stickR;
                apart &= distToHotbar(l, l.stickX, l.stickY) > l.stickR;
                apart &= distToHotbar(l, l.jumpX, l.jumpY) > l.jumpR;
                // As folgas também não podem invadir o controle vizinho.
                for (int i = 0; i < kSlots; ++i) {
                    const float left = l.hotbarX + l.slot * static_cast<float>(i);
                    for (float f : {0.02f, 0.98f}) {
                        const FrameInput in = tap(tc, left + l.slot * f, l.hotbarY + l.slot * f);
                        slotsWork &= in.selectSlot == i && !in.player.jump && !in.placeBlock;
                    }
                }
                for (int i = 0; i < 8; ++i) {
                    const float a = 0.785398f * static_cast<float>(i), r = l.jumpR * 0.98f;
                    const FrameInput in = tap(tc, l.jumpX + std::cos(a) * r, l.jumpY + std::sin(a) * r);
                    jumpWorks &= in.player.jump && in.selectSlot == -1;
                    const float sr = l.stickR * 0.98f;
                    stickWorks &= idle(tap(tc, l.stickX + std::cos(a) * sr, l.stickY + std::sin(a) * sr));
                }
                centerFree &= tap(tc, w * 0.5f, h * 0.5f).placeBlock;
            }
        }
    }
    CHECK(inside);
    CHECK(apart);
    CHECK(slotsWork);
    CHECK(jumpWorks);
    CHECK(stickWorks);
    CHECK(centerFree);
}

void testLayoutUnit() {
    // Paisagem normal: a altura manda. Janela estreita: a largura. Tablet: o limite dado.
    CHECK(near(computeHudLayout(kW, kH, kSlots).unit, kH));
    CHECK(near(computeHudLayout(kW, kH, kSlots).stickR, kH * 0.13f));
    CHECK(near(computeHudLayout(1088, 1812, kSlots).unit, 816));
    const HudLayout tablet = computeHudLayout(2560, 1600, kSlots, 1120);
    CHECK(near(tablet.unit, 1120));
    CHECK(near(tablet.stickR, 1120 * 0.13f));
    CHECK(near(tablet.jumpR, 1120 * 0.085f));

    // O limiar toque/arrasto acompanha a unidade, não a altura da tela.
    TouchControls tc;
    tc.setScreen(2560, 1600, kSlots, 1120);
    tc.onDown(2, 1700, 500, 1.0);
    tc.onMove(2, 1740, 500);  // 40 px: acima de 3% de 1120, abaixo de 3% de 1600
    tc.onUp(2, 1.1);
    CHECK(!poll(tc, 1.2).placeBlock);

    // Janela minimizada não derruba o layout.
    tc.setScreen(0, 0, kSlots);
    CHECK(near(tc.hud().unit, 1120));
}

void testLook() {
    TouchControls tc = phone();
    tc.onDown(7, kLookX, kLookY, 1.0);
    tc.onMove(7, kLookX + 108, kLookY + 54);
    FrameInput in = poll(tc, 1.1);
    CHECK(near(in.player.lookYaw, 0.3f));
    CHECK(near(in.player.lookPitch, -0.15f));
    CHECK(idle(poll(tc, 1.2)));  // o giro é entregue uma vez só
    tc.onUp(7, 1.25);
    CHECK(!poll(tc, 1.3).placeBlock);  // arrasto não é toque
    CHECK(tap(tc, kLookX, kLookY).placeBlock);
    CHECK(idle(poll(tc, 10.2)));
}

void testMoveStick() {
    TouchControls tc = phone();
    tc.onDown(3, 300, 700, 1.0);
    CHECK(idle(poll(tc, 1.0)));
    const float r = tc.hud().stickR;
    tc.onMove(3, 300 + r * 0.3f, 700 - r * 0.5f);
    FrameInput in = poll(tc, 1.1);
    CHECK(near(in.player.moveX, 0.3f));
    CHECK(near(in.player.moveZ, 0.5f));
    tc.onMove(3, 300 - r * 5, 700);  // além do curso: satura em 1
    in = poll(tc, 1.2);
    CHECK(near(in.player.moveX, -1.0f));
    CHECK(near(in.player.moveZ, 0.0f));
    // Segundo dedo do mesmo lado olha; o joystick continua com o primeiro.
    tc.onDown(5, 400, 500, 1.3);
    tc.onMove(5, 508, 500);
    in = poll(tc, 1.35);
    CHECK(near(in.player.moveX, -1.0f));
    CHECK(near(in.player.lookYaw, 0.3f));
    tc.onUp(3, 1.4);
    CHECK(poll(tc, 1.45).player.moveX == 0);
}

// Quebras de um dedo parado por 1 s e depois arrastado até t = 3 s, a 60 quadros por segundo.
void testBreakSurvivesDrag() {
    TouchControls tc = phone();
    const size_t vertsIdle = uiVerts(tc);
    tc.onDown(1, kLookX, kLookY, 0.0);
    int before = 0, after = 0;
    for (int f = 1; f <= 180; ++f) {
        const double t = f / 60.0;
        if (f == 60) CHECK(uiVerts(tc) > vertsIdle);
        if (f >= 60) tc.onMove(1, kLookX + static_cast<float>(f - 59) * 3.0f, kLookY);
        (f < 60 ? before : after) += poll(tc, t).breakBlock;
    }
    CHECK(before == 2);  // ~0,40 s e ~0,70 s
    CHECK(after >= 6 && after <= 7);
    CHECK(uiVerts(tc) > vertsIdle);  // anel visível enquanto quebra
    tc.onUp(1, 3.01);
    CHECK(idle(poll(tc, 3.02)));
    CHECK(uiVerts(tc) == vertsIdle);

    // Arrastar antes de começar a quebrar continua sendo só olhar.
    tc.onDown(1, kLookX, kLookY, 5.0);
    tc.onMove(1, kLookX + 40, kLookY);
    CHECK(!poll(tc, 5.5).breakBlock);
    CHECK(!poll(tc, 7.0).breakBlock);
}

void testQuickJump() {
    TouchControls tc = phone();
    const HudLayout l = tc.hud();
    CHECK(tap(tc, l.jumpX, l.jumpY).player.jump);  // desce e sobe antes do poll
    CHECK(!poll(tc, 10.2).player.jump);            // um pulso só
    tc.onDown(6, l.jumpX, l.jumpY, 11.0);
    CHECK(poll(tc, 11.1).player.jump);
    CHECK(poll(tc, 11.9).player.jump);  // segurar mantém o pulo (nadar)
    tc.onUp(6, 12.0);
    CHECK(!poll(tc, 12.1).player.jump);
}

void testCancel() {
    TouchControls tc = phone();
    const HudLayout l = tc.hud();
    // Uma ação pendente de cada tipo; nada pode sobrar para quando o app voltar.
    tc.onDown(1, kLookX, kLookY, 1.0);
    tc.onUp(1, 1.05);
    tc.onDown(1, l.jumpX, l.jumpY, 1.1);
    tc.onUp(1, 1.15);
    tc.onDown(1, l.hotbarX + l.slot * 6.5f, l.hotbarY + 5, 1.2);
    tc.onDown(2, kLookX, kLookY, 1.2);
    tc.onMove(2, kLookX - 90, kLookY + 70);
    tc.onDown(3, 300, 700, 1.2);
    tc.onMove(3, 420, 610);
    tc.onCancelAll();
    CHECK(idle(poll(tc, 99.0)));

    // onCancel solta só o ponteiro indicado, sem colocar bloco, e o dedo volta a servir depois.
    tc.onDown(3, 300, 700, 100.0);
    tc.onMove(3, 300 + l.stickR, 700);
    tc.onDown(8, kLookX, kLookY, 100.0);
    tc.onCancel(8);
    tc.onUp(8, 100.05);
    FrameInput in = poll(tc, 100.1);
    CHECK(!in.placeBlock);
    CHECK(near(in.player.moveX, 1.0f));
    CHECK(!poll(tc, 101.0).breakBlock);
    tc.onCancel(8);  // ponteiro desconhecido: sem efeito
    tc.onCancel(3);
    CHECK(idle(poll(tc, 101.1)));
    CHECK(tap(tc, kLookX, kLookY).placeBlock);
}

void testTouchSlack() {
    TouchControls tc = phone();
    const HudLayout l = tc.hud();
    const float slot7 = l.hotbarX + l.slot * 7.4f, right = l.hotbarX + l.slot * kSlots;
    const struct { float x, y; int slot; } hotbar[] = {
        {slot7, l.hotbarY - 4, 7},
        {slot7, l.hotbarY - l.slot * 0.33f, 7},
        {slot7, kH - 1, 7},
        {l.hotbarX - l.slot * 0.33f, l.hotbarY + 9, 0},
        {right + l.slot * 0.33f, l.hotbarY + 9, kSlots - 1},
    };
    for (const auto& c : hotbar) {
        const FrameInput in = tap(tc, c.x, c.y);
        CHECK(in.selectSlot == c.slot);
        CHECK(!in.placeBlock);
    }
    // Fora da folga a área volta a ser do mundo.
    CHECK(tap(tc, slot7, l.hotbarY - l.slot * 0.4f).placeBlock);

    const struct { float x, y; } jump[] = {
        {l.jumpX, l.jumpY + l.jumpR * 1.35f},
        {l.jumpX - l.jumpR * 1.2f, kH - 1},
        {kW - 1, l.jumpY - l.jumpR * 0.5f},
        {kW - 1, kH - 1},
        {l.jumpX - l.jumpR * 1.25f, l.jumpY},
    };
    for (const auto& c : jump) {
        const FrameInput in = tap(tc, c.x, c.y);
        CHECK(in.player.jump);
        CHECK(!in.placeBlock);
    }
    CHECK(tap(tc, l.jumpX, l.jumpY - l.jumpR * 1.4f).placeBlock);
    CHECK(tap(tc, l.jumpX - l.jumpR * 1.1f, l.jumpY - l.jumpR * 1.1f).placeBlock);
}

// Toques drenados da fila antes do primeiro quadro não podem girar a câmera.
void testBeforeScreen() {
    TouchControls tc;
    tc.onDown(1, 900, 500, 0.0);
    tc.onMove(1, 910, 510);
    CHECK(idle(poll(tc, 0.1)));
    tc.setScreen(kW, kH, kSlots);
    tc.onMove(1, 950, 560);
    tc.onUp(1, 0.2);
    CHECK(idle(poll(tc, 0.5)));
    CHECK(tap(tc, kLookX, kLookY).placeBlock);
}

}  // namespace

void runTouchTests() {
    testLayoutSweep();
    testLayoutUnit();
    testLook();
    testMoveStick();
    testBreakSurvivesDrag();
    testQuickJump();
    testCancel();
    testTouchSlack();
    testBeforeScreen();
}
