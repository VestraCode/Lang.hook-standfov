#pragma once
#include <vector>

namespace Esp {
    // normalized screen coords, origin top-left
    struct Box { float x, headY, feetY; };
    extern bool enabled;
    void Install();
    std::vector<Box> Snapshot();
    const char* Status();
}
