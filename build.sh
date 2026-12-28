#!/bin/sh
# NDK=/path/to/android-ndk ./build.sh   (imgui 1.89.9 in ./imgui)
B="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
"$B/aarch64-linux-android24-clang++" -O2 -std=c++20 -shared -fPIC -static-libstdc++ -Ijni -Iimgui -Iimgui/backends \
  jni/*.cpp imgui/imgui.cpp imgui/imgui_draw.cpp imgui/imgui_tables.cpp imgui/imgui_widgets.cpp imgui/backends/imgui_impl_opengl3.cpp \
  -o liblanghook.so -lEGL -lGLESv3 -llog -ldl -Wl,-z,max-page-size=16384 -s
