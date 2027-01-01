// Ponto de entrada Android (NativeActivity + android_native_app_glue, sem Java).
#include <android/configuration.h>
#include <android/input.h>
#include <android/native_window.h>
#include <android/window.h>
#include <android_native_app_glue.h>
#include <jni.h>
#include <sys/stat.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>

#include <atomic>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <memory>
#include <optional>
#include <string>

#include "core/log.h"
#include "game/game.h"

namespace {

// MotionEvent.FLAG_CANCELED (API 33): palma ou gesto do sistema. O NDK só define a versão para teclas.
constexpr int32_t kMotionFlagCanceled = 0x20;

// Espera entre tentativas enquanto nenhum quadro é apresentado (ex.: swapchain recusado).
constexpr int kRetryDelayMs = 50;

// Altura de tela (dp) a partir da qual os controles param de crescer (tablets).
constexpr float kHudMaxUnitDp = 560.0f;

double nowSeconds() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

// ---------------------------------------------------------------- JNI
// Com exceção pendente, qualquer chamada JNI seguinte abortaria o processo.
bool clearJniException(JNIEnv* env, const char* call) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionDescribe();
    env->ExceptionClear();
    LOGE("JNI: %s lançou exceção", call);
    return true;
}

// Chama um método sem argumentos que devolve objeto; nullptr em erro.
jobject callGetter(JNIEnv* env, jobject obj, const char* name, const char* signature) {
    jmethodID method = env->GetMethodID(env->GetObjectClass(obj), name, signature);
    jobject result = method ? env->CallObjectMethod(obj, method) : nullptr;
    return clearJniException(env, name) ? nullptr : result;
}

// Só na thread de UI: a View rejeita chamadas de outras threads.
void enterImmersiveMode(ANativeActivity* activity) {
    // Constantes de android.view.View.
    constexpr jint kHideNavigation = 0x2, kFullscreen = 0x4, kLayoutStable = 0x100;
    constexpr jint kLayoutHideNavigation = 0x200, kLayoutFullscreen = 0x400, kImmersiveSticky = 0x1000;
    JNIEnv* env = activity->env;  // a activity só expõe o env da thread de UI
    jobject window = callGetter(env, activity->clazz, "getWindow", "()Landroid/view/Window;");
    jobject decor = window ? callGetter(env, window, "getDecorView", "()Landroid/view/View;") : nullptr;
    if (!decor) return;
    jmethodID method = env->GetMethodID(env->GetObjectClass(decor), "setSystemUiVisibility", "(I)V");
    if (method)
        env->CallVoidMethod(decor, method, kHideNavigation | kFullscreen | kLayoutStable | kLayoutHideNavigation |
                                               kLayoutFullscreen | kImmersiveSticky);
    clearJniException(env, "setSystemUiVisibility");
}

using FocusCallback = void (*)(ANativeActivity*, int);
std::atomic<FocusCallback> glueFocusChanged{nullptr};

// O sistema mostra as barras de novo sempre que a janela perde o foco, então reaplica a cada ganho.
void onWindowFocusChanged(ANativeActivity* activity, int focused) {
    if (focused) enterImmersiveMode(activity);
    glueFocusChanged.load()(activity, focused);
}

// Voltar sai sem destruir a activity, como o botão Home. Pode ser chamado de qualquer thread.
void moveTaskToBack(ANativeActivity* activity) {
    JNIEnv* env = nullptr;
    if (activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK) {
        LOGE("AttachCurrentThread falhou");
        return;
    }
    jmethodID method = env->GetMethodID(env->GetObjectClass(activity->clazz), "moveTaskToBack", "(Z)Z");
    if (method) env->CallBooleanMethod(activity->clazz, method, static_cast<jboolean>(JNI_TRUE));
    clearJniException(env, "moveTaskToBack");
    activity->vm->DetachCurrentThread();
}

// ---------------------------------------------------------------- janela e ciclo de vida
struct AppState {
    Renderer renderer;
    std::unique_ptr<Game> game;
    bool focused = false;
    // Quadros apresentados quando a surface foi recriada pela última vez nesta janela.
    std::optional<uint64_t> recoveredAtFrame;
    bool canRender() const { return focused && game && renderer.hasSurface(); }
};

// Falha sem recuperação: sair é melhor do que deixar a tela preta.
void fail(android_app* app, const char* reason) {
    LOGE("%s; encerrando", reason);
    ANativeActivity_finish(app->activity);
}

std::string savePath(const ANativeActivity* activity) {
    const std::string dir = activity->internalDataPath;
    if (mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) LOGE("mkdir %s: %s", dir.c_str(), std::strerror(errno));
    return dir + "/world.vcs";
}

void createSurface(android_app* app, AppState& s) {
    if (!s.renderer.instance() &&
        !s.renderer.createInstance({VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME}, false)) {
        fail(app, "Falha ao criar instância Vulkan (aparelho sem Vulkan?)");
        return;
    }
    VkAndroidSurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    sci.window = app->window;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkResult r = vkCreateAndroidSurfaceKHR(s.renderer.instance(), &sci, nullptr, &surface);
    if (r == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR || r == VK_ERROR_SURFACE_LOST_KHR) {
        LOGE("vkCreateAndroidSurfaceKHR: %d; aguardando outra janela", r);
        return;
    }
    if (r != VK_SUCCESS) {
        fail(app, "vkCreateAndroidSurfaceKHR falhou");
        return;
    }
    if (!s.renderer.attachSurface(surface, static_cast<uint32_t>(ANativeWindow_getWidth(app->window)),
                                  static_cast<uint32_t>(ANativeWindow_getHeight(app->window)))) {
        s.renderer.detachSurface();
        fail(app, "Nenhuma GPU compatível com esta janela");
        return;
    }
    if (!s.game) {
        GameConfig cfg;
        cfg.touchUi = true;
        const int32_t density = AConfiguration_getDensity(app->config);
        if (density >= ACONFIGURATION_DENSITY_LOW && density < ACONFIGURATION_DENSITY_ANY)
            cfg.hudMaxUnit = kHudMaxUnitDp * static_cast<float>(density) / ACONFIGURATION_DENSITY_MEDIUM;
        cfg.savePath = savePath(app->activity);
        s.game = std::make_unique<Game>(s.renderer, cfg);
    }
    s.game->onRendererReady();
}

// Recria a surface perdida na mesma janela. Se ela se perder de novo sem apresentar nenhum quadro,
// fica sem surface (o laço bloqueia) até chegar outra janela.
void recoverSurface(android_app* app, AppState& s) {
    s.renderer.detachSurface();
    const uint64_t frames = s.renderer.presentedFrames();
    if (s.recoveredAtFrame == frames) {
        LOGE("Surface perdida de novo; aguardando outra janela");
        return;
    }
    s.recoveredAtFrame = frames;
    createSurface(app, s);
}

void onAppCmd(android_app* app, int32_t cmd) {
    auto& s = *static_cast<AppState*>(app->userData);
    switch (cmd) {
        case APP_CMD_INIT_WINDOW:
            s.recoveredAtFrame.reset();
            createSurface(app, s);
            break;
        case APP_CMD_PAUSE:
            if (s.game) s.game->saveIfDirty();
            break;
        case APP_CMD_TERM_WINDOW:
            // Último ponto em que o glue faz o sistema esperar por nós: depois daqui o processo pode morrer.
            if (s.game) {
                s.game->cancelInput();
                s.game->saveIfDirty();
            }
            s.renderer.detachSurface();
            break;
        case APP_CMD_GAINED_FOCUS: s.focused = true; break;
        case APP_CMD_LOST_FOCUS:
            s.focused = false;
            if (s.game) s.game->cancelInput();
            break;
        case APP_CMD_WINDOW_RESIZED:
        case APP_CMD_CONFIG_CHANGED:
        case APP_CMD_CONTENT_RECT_CHANGED:
            if (app->window && s.renderer.hasSurface())
                s.renderer.notifyResize(static_cast<uint32_t>(ANativeWindow_getWidth(app->window)),
                                        static_cast<uint32_t>(ANativeWindow_getHeight(app->window)));
            break;
        default: break;
    }
}

int32_t onKeyEvent(android_app* app, const AInputEvent* event) {
    if (AKeyEvent_getKeyCode(event) != AKEYCODE_BACK) return 0;
    if (AKeyEvent_getAction(event) == AKEY_EVENT_ACTION_UP && !(AKeyEvent_getFlags(event) & AKEY_EVENT_FLAG_CANCELED))
        moveTaskToBack(app->activity);
    return 1;  // o tratamento padrão encerraria a activity
}

int32_t onInputEvent(android_app* app, AInputEvent* event) {
    auto& s = *static_cast<AppState*>(app->userData);
    if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_KEY) return onKeyEvent(app, event);
    if (!s.game || AInputEvent_getType(event) != AINPUT_EVENT_TYPE_MOTION) return 0;
    TouchControls& tc = s.game->touch();
    int32_t action = AMotionEvent_getAction(event);
    int32_t masked = action & AMOTION_EVENT_ACTION_MASK;
    size_t index = static_cast<size_t>((action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >>
                                       AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT);
    // Hora do toque, não do processamento (mesma base de nowSeconds): uma travada não altera a duração.
    double t = static_cast<double>(AMotionEvent_getEventTime(event)) * 1e-9;
    switch (masked) {
        case AMOTION_EVENT_ACTION_DOWN:
        case AMOTION_EVENT_ACTION_POINTER_DOWN:
            tc.onDown(AMotionEvent_getPointerId(event, index), AMotionEvent_getX(event, index),
                      AMotionEvent_getY(event, index), t);
            break;
        case AMOTION_EVENT_ACTION_MOVE: {
            size_t count = AMotionEvent_getPointerCount(event);
            for (size_t i = 0; i < count; ++i)
                tc.onMove(AMotionEvent_getPointerId(event, i), AMotionEvent_getX(event, i), AMotionEvent_getY(event, i));
            break;
        }
        case AMOTION_EVENT_ACTION_UP:
        case AMOTION_EVENT_ACTION_POINTER_UP:
            if (AMotionEvent_getFlags(event) & kMotionFlagCanceled)
                tc.onCancel(AMotionEvent_getPointerId(event, index));
            else
                tc.onUp(AMotionEvent_getPointerId(event, index), t);
            break;
        case AMOTION_EVENT_ACTION_CANCEL: tc.onCancelAll(); break;
        default: break;
    }
    return 1;
}

}  // namespace

void android_main(android_app* app) {
    AppState state;
    app->userData = &state;
    app->onAppCmd = onAppCmd;
    app->onInputEvent = onInputEvent;
    // O foco só chega depois da janela, bem após esta troca.
    glueFocusChanged = app->activity->callbacks->onWindowFocusChanged;
    app->activity->callbacks->onWindowFocusChanged = onWindowFocusChanged;
    ANativeActivity_setWindowFlags(app->activity, AWINDOW_FLAG_KEEP_SCREEN_ON, 0);

    int timeoutMs = 0;
    while (!app->destroyRequested) {
        // Sem janela/foco: bloqueia esperando eventos (não gasta bateria).
        while (!app->destroyRequested) {
            android_poll_source* source = nullptr;
            int ident = ALooper_pollOnce(state.canRender() ? timeoutMs : -1, nullptr, nullptr,
                                         reinterpret_cast<void**>(&source));
            if (ident < 0 && ident != ALOOPER_POLL_CALLBACK) break;  // timeout / erro
            if (source) source->process(app, source);
            timeoutMs = 0;
        }
        if (app->destroyRequested) break;
        if (state.renderer.surfaceLost()) recoverSurface(app, state);
        if (!state.canRender()) continue;
        const uint64_t presented = state.renderer.presentedFrames();
        state.game->frame(nowSeconds(), FrameInput{});
        timeoutMs = state.renderer.presentedFrames() == presented ? kRetryDelayMs : 0;
    }
    if (state.game) state.game->saveIfDirty();
    state.game.reset();
    state.renderer.shutdown();
}
