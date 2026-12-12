LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
LOCAL_MODULE     := RMZREALICTISRAIN
LOCAL_SRC_FILES  := main.cpp $(patsubst $(LOCAL_PATH)/%,%,$(wildcard $(LOCAL_PATH)/mod/*.cpp))
LOCAL_C_INCLUDES := $(LOCAL_PATH)
LOCAL_CPPFLAGS   := -std=c++17 -O2
ifeq ($(TARGET_ARCH_ABI),armeabi-v7a)
  LOCAL_CPPFLAGS += -DAML32
endif
LOCAL_LDLIBS     := -llog
include $(BUILD_SHARED_LIBRARY)
