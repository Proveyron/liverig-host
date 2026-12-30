# LiveRig Gate VST3 (Windows or Android). See plugins/common/LrPlugin.cmake.
cmake_minimum_required(VERSION 3.22)
project(LiveRigGate VERSION 1.0.0 LANGUAGES CXX)
include(../common/LrPlugin.cmake)
lr_add_plugin(LiveRigGate "LiveRig Gate" GateVst3.cpp)
