// ESP for all live players. Zero hardcoded offsets — everything resolved at runtime via il2cpp API.
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <map>
#include <mutex>
#include <vector>
#include "common.h"
#include "dobby.h"
#include "elfsym.h"
#include "esp.h"

namespace {
    constexpr uint32_t kStaleMs = 100;
    constexpr float kSelfRadius = 0.6f;

    struct Vector3 { float x, y, z; };
    void* (*Invoke)(void*, void*, void**, void**);
    void* mMainCamera, *mWorldToScreen, *mPosition, *mTransform, *mWidth, *mHeight;
    size_t oBiped, oHead, oLeftFoot, oRightFoot;

    std::mutex lock;
    std::map<void*, std::pair<Esp::Box, uint32_t>> boxes;
    const char* state = "waiting";

    uint32_t NowMs() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000u + t.tv_nsec / 1000000u; }
    void* Ptr(void* obj, size_t offset) { return *(void**)((uintptr_t)obj + offset); }

    void* Call(void* method, void* obj, void* arg = nullptr) {
        void* args[1] = { arg };
        void* exc = nullptr;
        void* result = Invoke(method, obj, args, &exc);
        return exc ? nullptr : result;
    }
    template <class T> bool Value(void* method, void* obj, T& out, void* arg = nullptr) {
        void* boxed = Call(method, obj, arg);
        if (!boxed) return false;
        memcpy(&out, (char*)boxed + 0x10, sizeof(T));
        return true;
    }

    void Sample(void* player) {
        void* biped = Ptr(player, oBiped);
        if (!biped) return;
        void* head = Ptr(biped, oHead);
        void* left = Ptr(biped, oLeftFoot);
        void* right = Ptr(biped, oRightFoot);
        void* camera = Call(mMainCamera, nullptr);
        if (!head || !left || !right || !camera) return;

        Vector3 h, l, r, eye, sh, sf;
        int width = 0, height = 0;
        void* view = Call(mTransform, camera);
        if (!view || !Value(mPosition, view, eye)) return;
        if (!Value(mPosition, head, h) || !Value(mPosition, left, l) || !Value(mPosition, right, r)) return;
        float dx = h.x - eye.x, dy = h.y - eye.y, dz = h.z - eye.z;
        if (dx * dx + dy * dy + dz * dz < kSelfRadius * kSelfRadius) return;
        Vector3 feet = { (l.x + r.x) / 2, l.y < r.y ? l.y : r.y, (l.z + r.z) / 2 };
        if (!Value(mWorldToScreen, camera, sh, &h) || !Value(mWorldToScreen, camera, sf, &feet)) return;
        if (!Value(mWidth, nullptr, width) || !Value(mHeight, nullptr, height) || width <= 0 || height <= 0) return;

        std::lock_guard<std::mutex> g(lock);
        if (sh.z <= 0 || sf.z <= 0) { boxes.erase(player); return; }
        boxes[player] = { { sf.x / width, 1.0f - sh.y / height, 1.0f - sf.y / height }, NowMs() };
    }

    void (*old_Update)(void*, void*);
    void hook_Update(void* self, void* method) {
        old_Update(self, method);
        if (Esp::enabled) Sample(self);
    }
}

namespace Esp {
    bool enabled = false;
    const char* Status() { return state; }

    std::vector<Box> Snapshot() {
        std::vector<Box> out;
        std::lock_guard<std::mutex> g(lock);
        uint32_t now = NowMs();
        for (auto it = boxes.begin(); it != boxes.end();) {
            if (now - it->second.second > kStaleMs) it = boxes.erase(it);
            else { out.push_back(it->second.first); ++it; }
        }
        return out;
    }

    void Install() {
        auto sym = [](const char* name) -> void* {
            SymQuery q = { "libil2cpp.so", name, nullptr, false };
            dl_iterate_phdr(SymVisit, &q);
            return q.out;
        };
#define API(var, name, ret, ...) auto var = (ret (*)(__VA_ARGS__))sym(name); if (!var) { state = "no export: " name; return; }
        API(domain, "il2cpp_domain_get", void*)
        API(attach, "il2cpp_thread_attach", void*, void*)
        API(detach, "il2cpp_thread_detach", void, void*)
        API(assemblies, "il2cpp_domain_get_assemblies", void**, void*, size_t*)
        API(image, "il2cpp_assembly_get_image", void*, void*)
        API(classCount, "il2cpp_image_get_class_count", size_t, void*)
        API(imageClass, "il2cpp_image_get_class", void*, void*, size_t)
        API(className, "il2cpp_class_get_name", const char*, void*)
        API(classNs, "il2cpp_class_get_namespace", const char*, void*)
        API(parent, "il2cpp_class_get_parent", void*, void*)
        API(field, "il2cpp_class_get_field_from_name", void*, void*, const char*)
        API(offset, "il2cpp_field_get_offset", size_t, void*)
        API(method, "il2cpp_class_get_method_from_name", void*, void*, const char*, int)
        API(invoke, "il2cpp_runtime_invoke", void*, void*, void*, void**, void**)
#undef API
        Invoke = invoke;
        struct Attached { void* thread; void (*detach)(void*); ~Attached() { detach(thread); } } guard{ attach(domain()), detach };

        size_t n = 0;
        void** list = assemblies(domain(), &n);

        // sweep every class in every image, match by short name. no namespace assumption.
        auto findClass = [&](const char* name) -> void* {
            for (size_t i = 0; i < n; i++) {
                void* img = image(list[i]);
                size_t c = classCount(img);
                for (size_t j = 0; j < c; j++) {
                    void* k = imageClass(img, j);
                    if (!k) continue;
                    const char* cn = className(k);
                    if (cn && strcmp(cn, name) == 0) return k;
                }
            }
            return nullptr;
        };

        void* player = findClass("PlayerController");
        void* biped  = findClass("BipedMap");
        void* camera = findClass("Camera");
        void* component = findClass("Component");
        void* transform = findClass("Transform");
        void* screen = findClass("Screen");
        if (!player || !biped || !camera || !component || !transform || !screen) { state = "class not found"; return; }

        auto off = [&](void* k, const char* name, size_t& out) -> bool {
            void* f = field(k, name);
            if (!f) return false;
            out = offset(f);
            return true;
        };
        // field name candidates — il2cpp field names are what the C# source declared.
        auto offAny = [&](void* k, const char* const* names, size_t count, size_t& out) -> bool {
            for (size_t i = 0; i < count; i++) if (off(k, names[i], out)) return true;
            return false;
        };
        const char* bipedNames[] = { "_characterBiped", "characterBiped", "Biped" };
        const char* headNames[]  = { "Head", "head" };
        const char* leftNames[]  = { "LeftFoot", "leftFoot", "LeftLeg" };
        const char* rightNames[] = { "RightFoot", "rightFoot", "RightLeg" };
        if (!offAny(player, bipedNames, 3, oBiped) ||
            !offAny(biped, headNames, 2, oHead) ||
            !offAny(biped, leftNames, 3, oLeftFoot) ||
            !offAny(biped, rightNames, 3, oRightFoot)) { state = "field not found"; return; }

        mMainCamera    = method(camera, "get_main", 0);
        mWorldToScreen = method(camera, "WorldToScreenPoint", 1);
        mTransform     = method(component, "get_transform", 0);
        mPosition      = method(transform, "get_position", 0);
        mWidth         = method(screen, "get_width", 0);
        mHeight        = method(screen, "get_height", 0);
        void* update   = method(player, "Update", 0);
        if (!mMainCamera || !mWorldToScreen || !mTransform || !mPosition || !mWidth || !mHeight || !update) {
            state = "method not found"; return;
        }
        DobbyHook(*(void**)update, (void*)hook_Update, (void**)&old_Update);
        state = "ready";
    }
}