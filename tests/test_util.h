#pragma once
// Mini-harness dos testes do núcleo: CHECK conta falhas sem interromper os demais.
#include <cstdio>

extern int g_failed;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::printf("FALHOU %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failed;                                                   \
        }                                                                 \
    } while (0)

// Uma função por arquivo test_<área>.cpp, chamada por main.cpp.
void runTerrainTests();
void runWorldTests();
void runMesherTests();
void runStreamerTests();
void runSaveTests();
void runPlayerTests();
void runTouchTests();
void runRenderMathTests();  // math.h, mips e cores de textura
