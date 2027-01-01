// Versão desktop (Linux, XCB) — para iterar rápido no PC e testar sem celular.
// Funciona em X11 e em Wayland via XWayland.
// Controles: WASD mover, espaço pular, mouse olhar, botão esq. quebrar, dir. colocar,
// 1-9, 0/roda selecionar bloco, Esc libera o mouse, clique captura de novo.
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <xcb/xcb.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_xcb.h>

#include <cerrno>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>

#include "core/log.h"
#include "game/game.h"

namespace {

constexpr float kMouseSensitivity = 0.0025f;  // rad por pixel
constexpr int kMaxSpawn = 900000;             // folga até o limite de posição do save (1e6)
// Em --frames, quantas voltas do laço podem não apresentar nada antes de desistir.
constexpr int kMaxSkippedFrames = 500;
constexpr std::chrono::milliseconds kSkippedFrameDelay(10);

volatile sig_atomic_t g_quitSignal = 0;

void onQuitSignal(int) { g_quitSignal = 1; }

double nowSeconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// ---------------------------------------------------------------- linha de comando

struct Options {
    GameConfig game;
    int maxFrames = 0;      // 0 = sem limite
    float turnPerFrame = 0;
    bool walk = false;
};

const char kUsage[] =
    "Uso: voxelcraft [opções]\n"
    "  --radius N         distância de renderização em chunks, 2 a 24 (padrão: 8)\n"
    "  --seed N           semente do mundo, 0 a 4294967295 (padrão: 1337)\n"
    "  --save CAMINHO     arquivo do mundo (padrão: ~/.local/share/voxelcraft/world-<semente>.vcs)\n"
    "  --no-save          não carrega nem salva o mundo\n"
    "  --touch-ui         mostra a HUD touch\n"
    "  --spawn X Z        começa na terra firme mais próxima de (X, Z)\n"
    "  --look YAW PITCH   direção inicial da câmera, em radianos\n"
    "  --frames N         encerra após N frames apresentados; só salva se houver --save\n"
    "  --walk             anda para frente sozinho\n"
    "  --turn R           gira a câmera R rad por frame\n"
    "  --help             mostra esta ajuda\n";

bool parseInt(const char* text, long long min, long long max, long long& out) {
    char* end = nullptr;
    out = std::strtoll(text, &end, 10);  // fora da faixa de long long satura e cai no teste de limites
    return end != text && *end == '\0' && out >= min && out <= max;
}

bool parseFloat(const char* text, float& out) {
    char* end = nullptr;
    out = std::strtof(text, &end);
    return end != text && *end == '\0' && std::isfinite(out);
}

// Vazio (não salva) se não houver onde guardar.
std::string defaultSavePath(uint32_t seed) {
    namespace fs = std::filesystem;
    const char* xdg = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    fs::path dir;
    if (xdg && xdg[0] == '/') dir = xdg;  // a especificação XDG manda ignorar caminho relativo
    else if (home && home[0]) dir = fs::path(home) / ".local/share";
    else {
        LOGW("Sem HOME nem XDG_DATA_HOME: o mundo não será salvo");
        return {};
    }
    dir /= "voxelcraft";
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) LOGW("Não foi possível criar %s: %s", dir.c_str(), ec.message().c_str());
    return dir / ("world-" + std::to_string(seed) + ".vcs");
}

// Retorna o código de saída do programa ou -1 para continuar.
int parseArgs(int argc, char** argv, Options& opt) {
    bool useDefaultSave = true;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const int values = argc - 1 - i;  // argumentos restantes
        long long n = 0, m = 0;
        bool ok = true;
        if (a == "--help") {
            std::fputs(kUsage, stdout);
            return 0;
        } else if (a == "--frames") {
            ok = values >= 1 && parseInt(argv[++i], 1, INT_MAX, n);
            opt.maxFrames = static_cast<int>(n);
        } else if (a == "--radius") {
            ok = values >= 1 && parseInt(argv[++i], 2, 24, n);  // uma alocação Vulkan por malha: 24 fica abaixo do mínimo garantido (4096)
            opt.game.renderRadius = static_cast<int>(n);
        } else if (a == "--seed") {
            ok = values >= 1 && parseInt(argv[++i], 0, UINT32_MAX, n);
            opt.game.seed = static_cast<uint32_t>(n);
        } else if (a == "--turn") {
            ok = values >= 1 && parseFloat(argv[++i], opt.turnPerFrame);
        } else if (a == "--walk") {
            opt.walk = true;
        } else if (a == "--touch-ui") {
            opt.game.touchUi = true;
        } else if (a == "--look") {
            ok = values >= 2 && parseFloat(argv[++i], opt.game.spawnYaw) && parseFloat(argv[++i], opt.game.spawnPitch);
        } else if (a == "--spawn") {
            ok = values >= 2 && parseInt(argv[++i], -kMaxSpawn, kMaxSpawn, n) &&
                 parseInt(argv[++i], -kMaxSpawn, kMaxSpawn, m);
            opt.game.spawnX = static_cast<int>(n);
            opt.game.spawnZ = static_cast<int>(m);
        } else if (a == "--save") {
            ok = values >= 1 && argv[i + 1][0] != '\0';
            if (ok) opt.game.savePath = argv[++i];
        } else if (a == "--no-save") {
            opt.game.savePath.clear();
            useDefaultSave = false;
        } else {
            std::fprintf(stderr, "Opção desconhecida: %s\n\n%s", a.c_str(), kUsage);
            return 1;
        }
        if (!ok) {
            std::fprintf(stderr, "Valor ausente ou inválido para %s\n\n%s", a.c_str(), kUsage);
            return 1;
        }
    }
    if (opt.maxFrames > 0) useDefaultSave = false;  // teste automatizado: não lê nem altera o mundo do usuário
    if (useDefaultSave && opt.game.savePath.empty()) opt.game.savePath = defaultSavePath(opt.game.seed);
    return -1;
}

// ---------------------------------------------------------------- janela

// Keycodes X11 padrão (evdev + 8), válidos em qualquer layout físico QWERTY.
enum : uint8_t { KC_ESC = 9, KC_1 = 10, KC_W = 25, KC_A = 38, KC_S = 39, KC_D = 40, KC_SPACE = 65 };

struct Keys {
    bool w = false, a = false, s = false, d = false, space = false;
};

struct Window {
    xcb_connection_t* conn = nullptr;
    xcb_window_t id = XCB_NONE;
    xcb_atom_t wmDelete = XCB_ATOM_NONE;
    xcb_cursor_t invisible = XCB_NONE;  // cursor do modo "mouse capturado"
    uint16_t width = 1280, height = 720;

    // Com o mouse capturado, o ponteiro volta ao centro a cada frame em que se moveu.
    bool grabbed = false;
    int centerX = 0, centerY = 0;  // destino do último warp
    int mouseX = 0, mouseY = 0;    // última posição conhecida depois dele
    uint32_t warpSequence = 0;

    bool open();
    void close();
    void captureMouse();
    void releaseMouse();
    void onMotion(const xcb_generic_event_t* ev);
    void applyMouseLook(PlayerInput& in);

private:
    xcb_atom_t internAtom(const char* name);
    void warpToCenter();
};

xcb_atom_t Window::internAtom(const char* name) {
    xcb_intern_atom_reply_t* r =
        xcb_intern_atom_reply(conn, xcb_intern_atom(conn, 0, static_cast<uint16_t>(std::strlen(name)), name), nullptr);
    xcb_atom_t a = XCB_ATOM_NONE;
    if (r) a = r->atom;
    std::free(r);
    return a;
}

bool Window::open() {
    int screenNum = 0;
    conn = xcb_connect(nullptr, &screenNum);
    if (xcb_connection_has_error(conn)) {
        LOGE("Não foi possível conectar ao servidor X (DISPLAY)");
        return false;
    }
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(conn));
    for (int i = 0; i < screenNum; ++i) xcb_screen_next(&it);
    xcb_screen_t* screen = it.data;

    id = xcb_generate_id(conn);
    uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK;
    uint32_t values[2] = {screen->black_pixel,
                          XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE | XCB_EVENT_MASK_BUTTON_PRESS |
                              XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_STRUCTURE_NOTIFY |
                              XCB_EVENT_MASK_FOCUS_CHANGE};
    xcb_create_window(conn, XCB_COPY_FROM_PARENT, id, screen->root, 0, 0, width, height, 0,
                      XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, mask, values);
    const char* title = "VoxelCraft";
    xcb_change_property(conn, XCB_PROP_MODE_REPLACE, id, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8,
                        static_cast<uint32_t>(std::strlen(title)), title);
    xcb_atom_t wmProtocols = internAtom("WM_PROTOCOLS");
    wmDelete = internAtom("WM_DELETE_WINDOW");
    xcb_change_property(conn, XCB_PROP_MODE_REPLACE, id, wmProtocols, XCB_ATOM_ATOM, 32, 1, &wmDelete);
    xcb_map_window(conn, id);

    xcb_pixmap_t pix = xcb_generate_id(conn);
    xcb_create_pixmap(conn, 1, pix, id, 1, 1);
    invisible = xcb_generate_id(conn);
    xcb_create_cursor(conn, invisible, pix, pix, 0, 0, 0, 0, 0, 0, 0, 0);
    xcb_free_pixmap(conn, pix);
    xcb_flush(conn);
    return true;
}

void Window::close() {
    xcb_free_cursor(conn, invisible);
    xcb_destroy_window(conn, id);
    xcb_disconnect(conn);
}

void Window::warpToCenter() {
    mouseX = centerX = width / 2;
    mouseY = centerY = height / 2;
    warpSequence = xcb_warp_pointer(conn, XCB_NONE, id, 0, 0, 0, 0, static_cast<int16_t>(centerX),
                                    static_cast<int16_t>(centerY))
                       .sequence;
    xcb_flush(conn);
}

void Window::captureMouse() {
    xcb_grab_pointer_cookie_t cookie =
        xcb_grab_pointer(conn, 1, id, XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_BUTTON_PRESS,
                         XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC, id, invisible, XCB_CURRENT_TIME);
    xcb_grab_pointer_reply_t* reply = xcb_grab_pointer_reply(conn, cookie, nullptr);
    grabbed = reply && reply->status == XCB_GRAB_STATUS_SUCCESS;
    if (grabbed) warpToCenter();
    else LOGW("O servidor X recusou a captura do mouse (status %d)", reply ? reply->status : -1);
    std::free(reply);
}

void Window::releaseMouse() {
    if (!grabbed) return;
    grabbed = false;
    xcb_ungrab_pointer(conn, XCB_CURRENT_TIME);
    xcb_flush(conn);
}

void Window::onMotion(const xcb_generic_event_t* ev) {
    // O evento traz o número do último pedido que o servidor tinha atendido: se for anterior ao
    // warp, a posição não é relativa ao centro e contaria de novo um movimento já aplicado.
    if (!grabbed || static_cast<int32_t>(ev->full_sequence - warpSequence) < 0) return;
    auto* me = reinterpret_cast<const xcb_motion_notify_event_t*>(ev);
    mouseX = me->event_x;
    mouseY = me->event_y;
}

// Uma vez por frame, com a fila vazia. As posições são absolutas: só a última conta.
void Window::applyMouseLook(PlayerInput& in) {
    const int dx = mouseX - centerX, dy = mouseY - centerY;
    if (!grabbed || (dx == 0 && dy == 0)) return;
    in.lookYaw += static_cast<float>(dx) * kMouseSensitivity;
    in.lookPitch -= static_cast<float>(dy) * kMouseSensitivity;
    warpToCenter();
}

// ---------------------------------------------------------------- laço

// Esvazia a fila de eventos do X. Retorna false se o usuário fechou a janela.
bool pollEvents(Window& win, Renderer& renderer, Game& game, Keys& keys, FrameInput& in) {
    bool open = true;
    while (xcb_generic_event_t* ev = xcb_poll_for_event(win.conn)) {
        const int type = ev->response_type & 0x7F;
        switch (type) {
            case XCB_CLIENT_MESSAGE:
                if (reinterpret_cast<xcb_client_message_event_t*>(ev)->data.data32[0] == win.wmDelete) open = false;
                break;
            case XCB_CONFIGURE_NOTIFY: {
                auto* ce = reinterpret_cast<xcb_configure_notify_event_t*>(ev);
                if (ce->width != win.width || ce->height != win.height) {
                    win.width = ce->width;
                    win.height = ce->height;
                    renderer.notifyResize(win.width, win.height);
                }
                break;
            }
            case XCB_KEY_PRESS:
            case XCB_KEY_RELEASE: {
                // O X repete a tecla segurada como soltar+apertar, enviados juntos: como `keys` só é lido
                // com a fila vazia, o par não interrompe o movimento.
                const bool down = type == XCB_KEY_PRESS;
                const uint8_t kc = reinterpret_cast<xcb_key_press_event_t*>(ev)->detail;
                if (kc == KC_W) keys.w = down;
                else if (kc == KC_A) keys.a = down;
                else if (kc == KC_S) keys.s = down;
                else if (kc == KC_D) keys.d = down;
                else if (kc == KC_SPACE) {
                    keys.space = down;
                    if (down) in.player.jump = true;  // vale mesmo se soltar antes do próximo frame
                } else if (kc == KC_ESC && down) win.releaseMouse();
                else if (down && kc >= KC_1 && kc < KC_1 + kHotbarSize) in.selectSlot = kc - KC_1;  // 1..9, 0
                break;
            }
            case XCB_BUTTON_PRESS: {
                const uint8_t b = reinterpret_cast<xcb_button_press_event_t*>(ev)->detail;
                if (!win.grabbed) win.captureMouse();
                else if (b == 1) in.breakBlock = true;
                else if (b == 3) in.placeBlock = true;
                else if (b == 4) in.slotDelta -= 1;
                else if (b == 5) in.slotDelta += 1;
                break;
            }
            case XCB_MOTION_NOTIFY: win.onMotion(ev); break;
            case XCB_FOCUS_OUT: {
                keys = Keys{};
                // GRAB/UNGRAB: um atalho global pegou o teclado por um instante, a janela segue em uso.
                const uint8_t mode = reinterpret_cast<xcb_focus_out_event_t*>(ev)->mode;
                if (mode == XCB_NOTIFY_MODE_GRAB || mode == XCB_NOTIFY_MODE_UNGRAB) break;
                win.releaseMouse();
                game.cancelInput();
                break;
            }
            default: break;
        }
        std::free(ev);
    }
    return open;
}

// Duas janelas no mesmo mundo: a última a gravar apagaria as construções da outra.
// O descritor fica aberto de propósito; a trava cai com o processo, mesmo se ele for morto.
bool lockWorld(const std::string& savePath) {
    const std::string path = savePath + ".lock";
    const int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0) return true;
    if (fd >= 0 && errno == EWOULDBLOCK) {
        LOGE("%s já está aberto em outra janela (use --save ou --no-save)", savePath.c_str());
        return false;
    }
    LOGW("Sem trava em %s: %s", path.c_str(), std::strerror(errno));
    return true;
}

// Roda até o usuário sair, um sinal, um erro ou --frames. Retorna false em caso de erro.
bool runGame(Window& win, Renderer& renderer, const Options& opt) {
    Game game(renderer, opt.game);
    game.onRendererReady();

    const uint64_t maxFrames = static_cast<uint64_t>(opt.maxFrames);
    Keys keys;
    int skipped = 0;
    bool ok = true;
    while (!g_quitSignal) {
        FrameInput in;
        if (!pollEvents(win, renderer, game, keys, in)) break;
        if (xcb_connection_has_error(win.conn)) {
            LOGE("A conexão com o servidor X caiu");
            ok = false;
            break;
        }
        win.applyMouseLook(in.player);
        in.player.moveZ = opt.walk ? 1.0f : (keys.w ? 1.0f : 0.0f) - (keys.s ? 1.0f : 0.0f);
        in.player.moveX = (keys.d ? 1.0f : 0.0f) - (keys.a ? 1.0f : 0.0f);
        in.player.jump |= keys.space;
        in.player.lookYaw += opt.turnPerFrame;

        const uint64_t before = renderer.presentedFrames();
        game.frame(nowSeconds(), in);
        if (renderer.surfaceLost()) {
            LOGE("A surface da janela foi perdida");
            ok = false;
            break;
        }
        if (renderer.presentedFrames() == before) {
            if (maxFrames && ++skipped >= kMaxSkippedFrames) break;
            std::this_thread::sleep_for(kSkippedFrameDelay);  // sem swapchain nada segura o laço
        }
        if (maxFrames && renderer.presentedFrames() >= maxFrames) break;
    }
    game.saveIfDirty();

    if (maxFrames && (renderer.presentedFrames() < maxFrames || renderer.lastDrawnChunks() == 0)) {
        LOGE("--frames %d: %llu frame(s) apresentado(s), %u chunk(s) no último", opt.maxFrames,
             static_cast<unsigned long long>(renderer.presentedFrames()), renderer.lastDrawnChunks());
        ok = false;
    }
    return ok;
}

}  // namespace

// Códigos de saída: 0 = ok, 1 = argumentos ou execução, 2 = erros de validação do Vulkan.
int main(int argc, char** argv) {
    Options opt;
    const int exitCode = parseArgs(argc, argv, opt);
    if (exitCode >= 0) return exitCode;
    const char* validationEnv = std::getenv("VC_VALIDATION");
    const bool validation = validationEnv && std::strcmp(validationEnv, "0") != 0;

    if (!opt.game.savePath.empty() && !lockWorld(opt.game.savePath)) return 1;

    // Ctrl+C, kill, fechar o terminal e `| head` saem pelo fim do laço, que salva o mundo.
    struct sigaction action {};
    action.sa_handler = onQuitSignal;
    for (int sig : {SIGINT, SIGTERM, SIGHUP, SIGPIPE}) sigaction(sig, &action, nullptr);

    Window win;
    if (!win.open()) return 1;

    Renderer renderer;
    if (!renderer.createInstance({VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_XCB_SURFACE_EXTENSION_NAME}, validation))
        return 1;
    VkXcbSurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR};
    sci.connection = win.conn;
    sci.window = win.id;
    VkSurfaceKHR surface;
    if (vkCreateXcbSurfaceKHR(renderer.instance(), &sci, nullptr, &surface) != VK_SUCCESS) {
        LOGE("vkCreateXcbSurfaceKHR falhou");
        return 1;
    }
    if (!renderer.attachSurface(surface, win.width, win.height)) return 1;

    const bool ok = runGame(win, renderer, opt);  // salva e destrói o Game antes do renderer
    renderer.shutdown();
    win.close();
    // Lido só agora: vazamentos são acusados ao destruir o device.
    if (const uint32_t errors = renderer.validationErrors()) {
        LOGE("%u erro(s) de validação", errors);
        return 2;
    }
    return ok ? 0 : 1;
}
