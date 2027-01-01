// Testes do núcleo (sem GPU). Uso: core_tests [área ...]   (sem argumentos: todas)
#include <cstring>

#include "test_util.h"

int g_failed = 0;

int main(int argc, char** argv) {
    const struct { const char* name; void (*run)(); } suites[] = {
        {"terrain", runTerrainTests}, {"world", runWorldTests},   {"mesher", runMesherTests},
        {"streamer", runStreamerTests}, {"save", runSaveTests},   {"player", runPlayerTests},
        {"touch", runTouchTests},     {"render_math", runRenderMathTests},
    };
    for (int i = 1; i < argc; ++i) {
        bool known = false;
        for (const auto& s : suites) known |= std::strcmp(argv[i], s.name) == 0;
        if (!known) {
            std::printf("Área desconhecida: %s\n", argv[i]);
            return 2;
        }
    }
    for (const auto& s : suites) {
        bool selected = argc == 1;
        for (int i = 1; i < argc; ++i) selected |= std::strcmp(argv[i], s.name) == 0;
        if (!selected) continue;
        const int before = g_failed;
        s.run();
        std::printf("%-12s %s\n", s.name, g_failed == before ? "ok" : "FALHOU");
    }
    if (g_failed) std::printf("%d verificação(ões) falharam\n", g_failed);
    return g_failed ? 1 : 0;
}
