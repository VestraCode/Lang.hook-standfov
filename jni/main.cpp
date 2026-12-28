#include <jni.h>
#include <pthread.h>
#include <unistd.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <link.h>
#include <dlfcn.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "dobby.h"
#include <atomic>
#include "common.h"
#include "esp.h"

// ---------------- touch input ----------------
bool HandleInputEvent(JNIEnv *env, int motionEvent, int x, int y, int p);

typedef enum { TOUCH_ACTION_DOWN = 0, TOUCH_ACTION_UP, TOUCH_ACTION_MOVE } TOUCH_ACTION;

typedef struct {
    TOUCH_ACTION action;
    float x;
    float y;
    int pointers;
    float y_velocity;
    float x_velocity;
}TOUCH_EVENT;
TOUCH_EVENT g_LastTouchEvent;

bool  HandleInputEvent(JNIEnv *env, int motionEvent, int x, int y, int p) {
    float velocity_y = (float)((float)y - g_LastTouchEvent.y) / 100.f;
    g_LastTouchEvent = {.action = (TOUCH_ACTION) motionEvent, .x = static_cast<float>(x), .y = static_cast<float>(y), .pointers = p, .y_velocity = velocity_y};
    ImGuiIO &io = ImGui::GetIO();
    io.MousePos.x = g_LastTouchEvent.x;
    io.MousePos.y = g_LastTouchEvent.y;
    if(motionEvent == 2){
        if (g_LastTouchEvent.pointers > 1) {
            io.MouseWheel = g_LastTouchEvent.y_velocity;
            io.MouseDown[0] = false;
        }
        else {
            io.MouseWheel = 0;
        }
    }
    if(motionEvent == 0){
        io.MouseDown[0] = true;
    }
    if(motionEvent == 1){
        io.MouseDown[0] = false;
    }
    return true;
}

// newer Unity passes an extra int, forwarding it is safe for both signatures
jboolean (*old_nativeInjectEvent)(JNIEnv*, jobject, jobject, jint);
jboolean hook_nativeInjectEvent(JNIEnv* env, jobject instance, jobject event, jint extra) {
    jclass MotionEvent = env->FindClass("android/view/MotionEvent");
    if (!env->IsInstanceOf(event, MotionEvent)) {
        env->DeleteLocalRef(MotionEvent);
        return old_nativeInjectEvent(env, instance, event, extra);
    }
    int action = env->CallIntMethod(event, env->GetMethodID(MotionEvent, "getActionMasked", "()I"));
    float x = env->CallFloatMethod(event, env->GetMethodID(MotionEvent, "getX", "()F"));
    float y = env->CallFloatMethod(event, env->GetMethodID(MotionEvent, "getY", "()F"));
    int count = env->CallIntMethod(event, env->GetMethodID(MotionEvent, "getPointerCount", "()I"));
    HandleInputEvent(env, action, x, y, count);
    env->DeleteLocalRef(MotionEvent);

    static bool menuGesture = false;
    if (action == 0) menuGesture = x >= gX0 && x <= gX1 && y >= gY0 && y <= gY1;
    if (menuGesture) return JNI_TRUE;
    return old_nativeInjectEvent(env, instance, event, extra);
}

jint (*old_RegisterNatives )(JNIEnv*, jclass, JNINativeMethod*,jint);
jint hook_RegisterNatives(JNIEnv* env, jclass destinationClass, JNINativeMethod* methods,
                          jint totalMethodCount){

    int currentNativeMethodNumeration;
    for (currentNativeMethodNumeration = 0; currentNativeMethodNumeration < totalMethodCount; ++currentNativeMethodNumeration )
    {
        if (!strcmp(methods[currentNativeMethodNumeration].name, ("nativeInjectEvent")) ){
            DobbyHook(methods[currentNativeMethodNumeration].fnPtr, (void*)hook_nativeInjectEvent, (void **)&old_nativeInjectEvent);
        }
    }
    return old_RegisterNatives(env, destinationClass, methods, totalMethodCount);
}

// frames rendered so far, il2cpp is surely initialized after a few hundred
static std::atomic<int> gFrames{0};
static constexpr int kWarmupFrames = 300;
// button rect, used by the touch hook
static std::atomic<float> gX0{0}, gY0{0}, gX1{0}, gY1{0};

static void DrawOverlay(float w, float h) {
    float u = h / 540.0f;
    ImGui::SetNextWindowPos(ImVec2(10 * u, 10 * u), ImGuiCond_FirstUseEver);
    ImGui::Begin("##esp", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings);
    if (ImGui::Button(Esp::enabled ? "bot esp: on" : "bot esp: off", ImVec2(0, 34 * u))) Esp::enabled = !Esp::enabled;
    ImGui::TextUnformatted(Esp::Status());
    ImVec2 p = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    gX0 = p.x; gY0 = p.y; gX1 = p.x + size.x; gY1 = p.y + size.y;
    ImGui::End();
    if (!Esp::enabled) return;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    for (const Esp::Box& b : Esp::Snapshot()) {
        float height = (b.feetY - b.headY) * h;
        if (height <= 0.0f) continue;
        float x = b.x * w, half = height * 0.25f;
        dl->AddRect(ImVec2(x - half, b.headY * h - height * 0.1f), ImVec2(x + half, b.feetY * h),
                    IM_COL32(150, 110, 255, 255), 0.0f, 0, 2.0f * u);
    }
}

// ---------------- egl ----------------
static EGLBoolean (*old_eglSwapBuffers)(EGLDisplay, EGLSurface);
static EGLBoolean hook_eglSwapBuffers(EGLDisplay dpy, EGLSurface surf) {
    EGLint w = 0, h = 0;
    eglQuerySurface(dpy, surf, EGL_WIDTH, &w);
    eglQuerySurface(dpy, surf, EGL_HEIGHT, &h);
    if (w < 100 || h < 100) return old_eglSwapBuffers(dpy, surf);
    gFrames++;

    ImGuiIO& io = ImGui::GetIO();
    static bool init = false;
    if (!init) {
        io.IniFilename = nullptr;
        float u = h / 540.0f;
        ImFontConfig font;
        font.SizePixels = 14.0f * u;
        io.Fonts->AddFontDefault(&font);
        ImGui::StyleColorsDark();
        ImGuiStyle& st = ImGui::GetStyle();
        st.ScaleAllSizes(u);
        st.WindowRounding = 10 * u;
        st.FrameRounding = 6 * u;
        st.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.30f, 0.20f, 0.60f, 1.0f);
        ImGui_ImplOpenGL3_Init("#version 300 es");
        init = true;
    }
    io.DisplaySize = ImVec2((float)w, (float)h);
    static timespec last;
    timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    float dt = (now.tv_sec - last.tv_sec) + (now.tv_nsec - last.tv_nsec) / 1e9f;
    io.DeltaTime = dt > 0.0f && dt < 1.0f ? dt : 1.0f / 60.0f;
    last = now;

    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
    DrawOverlay((float)w, (float)h);
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    return old_eglSwapBuffers(dpy, surf);
}

void StartBackend(JNIEnv* env){
    ImGui::CreateContext();              // touches can arrive before the first frame
    DobbyHook((void*)env->functions->RegisterNatives, (void*)hook_RegisterNatives, (void **)&old_RegisterNatives);
}

static int FindIl2cpp(dl_phdr_info* info, size_t, void* out) {
    if (info->dlpi_name && strstr(info->dlpi_name, "libil2cpp.so")) { *(uintptr_t*)out = info->dlpi_addr; return 1; }
    return 0;
}

static void* hack_thread(void*) {
    void* egl = dlopen("libEGL.so", RTLD_NOW);
    void* swap = egl ? dlsym(egl, "eglSwapBuffers") : nullptr;
    if (swap) DobbyHook(swap, (void*)hook_eglSwapBuffers, (void**)&old_eglSwapBuffers);
    uintptr_t base = 0;
    while (!base) { dl_iterate_phdr(FindIl2cpp, &base); usleep(200000); }
    while (gFrames < kWarmupFrames) usleep(200000);
    Esp::Install();
    return nullptr;
}

JavaVM* publicVM;
JNIEnv* publicEnv;
JNIEXPORT jint JNICALL
JNI_OnLoad(JavaVM *vm, void *reserved) {
    JNIEnv *globalEnv;
    vm->GetEnv((void **) &globalEnv, JNI_VERSION_1_6);
    publicVM = vm;
    publicEnv = globalEnv;
    StartBackend(globalEnv);
    pthread_t hacks;
    pthread_create(&hacks, NULL, hack_thread, NULL);

    return JNI_VERSION_1_6;
}

JNIEXPORT void JNICALL
JNI_OnUnload(JavaVM *vm, void *reserved) {}
