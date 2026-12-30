cmake_minimum_required(VERSION 3.22)
project(LiveRigHost VERSION 0.9.34)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # no VC++ redistributable needed
option(LIVERIG_DIRECT2D "Draw Windows windows with JUCE's Direct2D backend instead of the software renderer" OFF)
# JUCE 8.0.12: a local checkout next to this folder if there is one, otherwise downloaded
set(LIVERIG_JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../deps/JUCE" CACHE PATH "JUCE checkout")
if(EXISTS "${LIVERIG_JUCE_DIR}/CMakeLists.txt")
    add_subdirectory("${LIVERIG_JUCE_DIR}" JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.12 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)

    # JUCE 8 opens every Windows window with its Direct2D backend, which paints at the monitor's vblank and
    # won't start a frame until the previous one is on screen: a button's press, a menu's highlight, a dialog
    # appearing all show two or three frames (30-50 ms) late, and each pop-up first builds its own Direct3D
    # device and swap chain. The software renderer has no such gate, and a repaint can be flushed to the screen
    # at once (ComponentPeer::performAnyPendingRepaintsNow), so a click is on screen within a millisecond.
    # The patch is the one token in the window's creation: 1 selects Direct2D, 0 the software renderer.
    # Only the downloaded copy is patched - a checkout pointed at by LIVERIG_JUCE_DIR is shared with other
    # projects. To compare, configure with -DLIVERIG_DIRECT2D=ON (and back with =OFF).
    set(LIVERIG_WINDOWING_CPP "${juce_SOURCE_DIR}/modules/juce_gui_basics/native/juce_Windowing_windows.cpp")
    file(READ "${LIVERIG_WINDOWING_CPP}" _liverig_windowing)
    if(LIVERIG_DIRECT2D)
        set(_liverig_engine 1)
        set(_liverig_renderer "Direct2D")
        string(REPLACE "new HWNDComponentPeer { *this, styleFlags, (HWND) parentHWND, false, 0 }"
                       "new HWNDComponentPeer { *this, styleFlags, (HWND) parentHWND, false, 1 }"
                       _liverig_windowing_patched "${_liverig_windowing}")
    else()
        set(_liverig_engine 0)
        set(_liverig_renderer "software")
        string(REPLACE "new HWNDComponentPeer { *this, styleFlags, (HWND) parentHWND, false, 1 }"
                       "new HWNDComponentPeer { *this, styleFlags, (HWND) parentHWND, false, 0 }"
                       _liverig_windowing_patched "${_liverig_windowing}")
    endif()
    if(NOT _liverig_windowing STREQUAL _liverig_windowing_patched)
        file(WRITE "${LIVERIG_WINDOWING_CPP}" "${_liverig_windowing_patched}")
        message(STATUS "LiveRig: JUCE windows draw with the ${_liverig_renderer} renderer")
    elseif(_liverig_windowing MATCHES "parentHWND, false, ${_liverig_engine} \\}")
        message(STATUS "LiveRig: JUCE windows already draw with the ${_liverig_renderer} renderer")
    else()
        message(WARNING "LiveRig: juce_Windowing_windows.cpp changed shape; only the main window will use the "
                        "software renderer (Source/Main.cpp switches it at runtime)")
    endif()
endif()

juce_add_gui_app(LiveRigHost
    PRODUCT_NAME "LiveRig Host"
    COMPANY_NAME "Proveyron"
    ICON_BIG resources/icon/liverig_icon.png
    ICON_SMALL resources/icon/liverig_icon.png
    VERSION 0.9.34)

target_sources(LiveRigHost PRIVATE
    Source/Main.cpp
    Source/SplashWin.cpp
    Source/KeepAwakeWin.cpp
    Source/Engine.cpp
    Source/Rack.cpp
    Source/Mixer.cpp
    Source/PluginManager.cpp
    Source/About.cpp
    Source/Aes67.cpp
    Source/Aes67Net.cpp
    Source/ManualShots.cpp
    Source/BuiltinPlugins.cpp
    Source/HardwarePanel.cpp
    Source/HardwareSpecs.cpp
    Source/ControlCatalog.cpp
    Source/UsbAudio.cpp
    Source/Recorder.cpp
    Source/RecordPanel.cpp
    Source/Picker.cpp
    Source/Matrix.cpp
    Source/ScreenGrab.cpp
    Source/ChainBrowser.cpp
    Source/Overlay.cpp
    Source/AutoTasks.cpp
    Source/RemoteLink.cpp
    Source/RemoteGuiWin.cpp
    Source/Ui24R.cpp
    Source/Ui24RPanel.cpp
    Source/ConsoleCatalog.cpp
    Source/Chat.cpp
    Source/Automation.cpp)

target_compile_definitions(LiveRigHost PRIVATE
    JUCE_ASIO=1
    JUCE_WASAPI=1
    JUCE_DIRECTSOUND=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_VST=0
    JUCE_PLUGINHOST_LADSPA=0
    JUCE_PLUGINHOST_LV2=0
    JUCE_PLUGINHOST_ARA=0
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_USE_CAMERA=0
    LIVERIG_HAS_MP3=1
    JUCE_USE_MP3AUDIOFORMAT=1   # reading MP3 back: the recorder's self-test checks what it wrote
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:LiveRigHost,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:LiveRigHost,JUCE_VERSION>")

target_compile_options(LiveRigHost PRIVATE /utf-8)
# link-time optimisation: cross-module inlining of the engine/DSP hot paths in Release
include(CheckIPOSupported)
check_ipo_supported(RESULT _liverig_ipo LANGUAGES CXX)
if(_liverig_ipo)
    set_property(TARGET LiveRigHost PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
endif()

# the plugin panels' fonts (SIL OFL): resources/fonts, built in as BinaryData
juce_add_binary_data(LiveRigFonts SOURCES
    resources/fonts/BarlowSemiCondensed-Medium.ttf
    resources/fonts/BarlowSemiCondensed-Bold.ttf
    resources/fonts/ShareTechMono-Regular.ttf
resources/textures/metal_scratched.jpg
resources/textures/vu_amber.jpg
resources/consoles.json
resources/splash_audio.png
tools/liverig_stt.py)

# shine, the MP3 encoder for recording (C, LGPL): its own small library
file(GLOB SHINE_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/shine/*.c")
add_library(shine STATIC ${SHINE_SOURCES})
set_target_properties(shine PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_definitions(shine PRIVATE _CRT_SECURE_NO_WARNINGS)
if(MSVC)
    target_compile_options(shine PRIVATE "/FI${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/shine_msvc.h" /wd4244 /wd4267 /wd4305)
endif()

# RNNoise, the voice denoiser (C, BSD-3): its own library, warnings off (external code)
file(GLOB RNNOISE_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/rnnoise/*.c")
add_library(rnnoise STATIC ${RNNOISE_SOURCES})
set_target_properties(rnnoise PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_definitions(rnnoise PRIVATE _CRT_SECURE_NO_WARNINGS)
if (MSVC)
    target_compile_options(rnnoise PRIVATE /w /bigobj)
else()
    target_compile_options(rnnoise PRIVATE -w)
endif()

target_link_libraries(LiveRigHost PRIVATE
    rnnoise
    shine
    LiveRigFonts
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_audio_devices
    PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags)

# libjpeg-turbo (BSD-style, prebuilt in thirdparty/turbojpeg): the remote plugin window's frames are JPEGs, and its
# encoder is several times faster than the jpeglib JUCE carries. Only the Windows host encodes; the controller decodes.
if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/turbojpeg/lib/turbojpeg-static.lib")
    target_include_directories(LiveRigHost PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/turbojpeg/include")
    target_compile_definitions(LiveRigHost PRIVATE LIVERIG_TURBOJPEG=1)
    target_link_libraries(LiveRigHost PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/turbojpeg/lib/turbojpeg-static.lib")
    message(STATUS "LiveRig: remote plugin frames use libjpeg-turbo")
endif()
