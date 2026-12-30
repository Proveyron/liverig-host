# LiveRig GEQ31 VST3 (Windows or Android). See plugins/common/LrPlugin.cmake.
cmake_minimum_required(VERSION 3.22)
project(LiveRigGEQ31 VERSION 1.0.0 LANGUAGES CXX)
include(../common/LrPlugin.cmake)
lr_add_plugin(LiveRigGEQ31 "LiveRig GEQ31" Geq31Vst3.cpp)
