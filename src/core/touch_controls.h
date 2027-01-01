#pragma once
#include <array>
#include <limits>

#include "game_input.h"
#include "ui.h"

// Posições dos elementos da HUD em pixels lógicos.
struct HudLayout {
    float unit = 0;  // escala dos controles: altura da tela, limitada pela largura e por maxUnit
    float slot = 0, hotbarX = 0, hotbarY = 0;  // hotbar centralizada embaixo
    float jumpX = 0, jumpY = 0, jumpR = 0;     // botão de pulo (direita)
    float stickX = 0, stickY = 0, stickR = 0;  // posição de repouso do joystick (esquerda)
};
HudLayout computeHudLayout(float w, float h, int hotbarSize, float maxUnit = std::numeric_limits<float>::infinity());

// Controles touch estilo mobile:
//  - 40% da esquerda: joystick virtual (nasce onde o dedo toca)
//  - resto da tela: arrastar = olhar; toque curto = colocar bloco; segurar = quebrar
//    (o arrasto impede começar a quebrar, mas não interrompe a quebra já iniciada)
//  - botão de pulo à direita, hotbar embaixo (toque seleciona)
class TouchControls {
public:
    // maxUnit (px) impede que os controles cresçam demais em tablets. Toques anteriores à
    // primeira chamada são ignorados: sem tamanho de tela não há como interpretá-los.
    void setScreen(float w, float h, int hotbarSize, float maxUnit = std::numeric_limits<float>::infinity());
    const HudLayout& hud() const { return hud_; }

    void onDown(int id, float x, float y, double t);
    void onMove(int id, float x, float y);
    void onUp(int id, double t);
    void onCancel(int id);  // solta um ponteiro sem gerar toque (ex.: palma rejeitada pelo sistema)
    void onCancelAll();     // solta tudo e descarta as ações ainda não lidas por poll

    void poll(double t, FrameInput& out);  // chamado 1x por frame
    void buildUi(UiBuilder& ui) const;

private:
    enum class Role { Idle, Move, Look, Jump, Hotbar };
    struct Touch {
        int id = -1;
        Role role = Role::Idle;
        float x0 = 0, y0 = 0, x = 0, y = 0, lastX = 0, lastY = 0;
        double t0 = 0, lastBreak = 0;
        bool moved = false, breaking = false;
    };
    Touch* find(int id);

    std::array<Touch, 10> touches_{};
    float w_ = 0, h_ = 0;  // 0 = setScreen ainda não chamado
    int hotbarSize_ = 1;
    HudLayout hud_;
    float pendingYaw_ = 0, pendingPitch_ = 0;
    bool pendingPlace_ = false;
    bool pendingJump_ = false;  // toque que começa e termina entre dois polls também pula
    int pendingSlot_ = -1;
};
