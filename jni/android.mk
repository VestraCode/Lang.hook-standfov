# jni/Android.mk
LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE    := esp
LOCAL_SRC_FILES := esp.cpp main.cpp
LOCAL_CPPFLAGS  := -std=c++20 -fexceptions -frtti
LOCAL_LDLIBS    := -llog -ldl
include $(BUILD_SHARED_LIBRARY)