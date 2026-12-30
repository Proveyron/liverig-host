# LiveRig Comp VST3 (Windows or Android). See plugins/common/LrPlugin.cmake.
cmake_minimum_required(VERSION 3.22)
project(LiveRigComp VERSION 1.0.0 LANGUAGES CXX)
include(../common/LrPlugin.cmake)
lr_add_plugin(LiveRigComp "LiveRig Comp" CompVst3.cpp)
