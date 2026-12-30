# LiveRig EQ15 VST3 (Windows or Android). See plugins/common/LrPlugin.cmake:
#   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DVST3_SDK=<vst3sdk>
#   Android: add -DCMAKE_TOOLCHAIN_FILE=<ndk>/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=26
cmake_minimum_required(VERSION 3.22)
project(LiveRigEQ15 VERSION 1.1.0 LANGUAGES CXX)
include(../common/LrPlugin.cmake)
lr_add_plugin(LiveRigEQ15 "LiveRig EQ15" Eq7Vst3.cpp)
