// DobbyHook on top of And64InlineHook (Dobby master does not build with this toolchain)
#pragma once
#include "And64InlineHook.hpp"
static inline int DobbyHook(void* address, void* replace_func, void** origin_func) {
    A64HookFunction(address, replace_func, origin_func);
    return origin_func && *origin_func ? 0 : -1;
}
