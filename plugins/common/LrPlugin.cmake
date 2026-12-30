# lr_add_plugin(<target> "<Plugin Name>" <sources...>): a LiveRig VST3 plugin built from the VST3 SDK
# (no JUCE inside) into a standard bundle, for Windows or Android (pass the NDK toolchain):
#   build/<Plugin Name>.vst3/Contents/<x86_64-win | aarch64-linux>/<Plugin Name>.(vst3|so)
# Needs -DVST3_SDK=<folder with base, pluginterfaces and public.sdk>.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(VST3_SDK "" CACHE PATH "Folder with the VST3 SDK's base, pluginterfaces and public.sdk")
if(NOT EXISTS "${VST3_SDK}/pluginterfaces/base/funknown.h")
    message(FATAL_ERROR "Set VST3_SDK to the VST3 SDK folder (base, pluginterfaces, public.sdk)")
endif()

function(lr_add_plugin target pluginName)
    set(S "${VST3_SDK}")
    set(sdk
        ${S}/base/source/baseiids.cpp ${S}/base/source/fbuffer.cpp ${S}/base/source/fdebug.cpp
        ${S}/base/source/fobject.cpp ${S}/base/source/fstreamer.cpp ${S}/base/source/fstring.cpp
        ${S}/base/source/updatehandler.cpp ${S}/base/thread/source/flock.cpp
        ${S}/pluginterfaces/base/conststringtable.cpp ${S}/pluginterfaces/base/coreiids.cpp
        ${S}/pluginterfaces/base/funknown.cpp ${S}/pluginterfaces/base/ustring.cpp
        ${S}/public.sdk/source/common/commoniids.cpp ${S}/public.sdk/source/common/pluginview.cpp
        ${S}/public.sdk/source/main/pluginfactory.cpp ${S}/public.sdk/source/main/moduleinit.cpp
        ${S}/public.sdk/source/vst/vstsinglecomponenteffect.cpp   # includes vsteditcontroller.cpp
        ${S}/public.sdk/source/vst/vstbus.cpp ${S}/public.sdk/source/vst/vstcomponentbase.cpp
        ${S}/public.sdk/source/vst/vstinitiids.cpp ${S}/public.sdk/source/vst/vstparameters.cpp)
    if(WIN32)
        list(APPEND sdk ${S}/public.sdk/source/main/dllmain.cpp)
        set(arch "x86_64-win")
        set(suffix ".vst3")
    else()
        list(APPEND sdk ${S}/public.sdk/source/main/linuxmain.cpp ${S}/base/source/timer.cpp)
        set(arch "${CMAKE_SYSTEM_PROCESSOR}-linux")   # aarch64-linux on Android arm64: what JUCE's host looks for
        set(suffix ".so")
    endif()

    add_library(${target} MODULE ${ARGN} ${sdk})
    target_include_directories(${target} PRIVATE "${S}" "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    target_compile_definitions(${target} PRIVATE RELEASE=1)
    set_target_properties(${target} PROPERTIES
        OUTPUT_NAME "${pluginName}" PREFIX "" SUFFIX "${suffix}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/${pluginName}.vst3/Contents/${arch}"
        CXX_VISIBILITY_PRESET hidden)
    if(MSVC)
        set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")   # no VC++ redistributable
        target_compile_options(${target} PRIVATE /utf-8)
    else()
        target_link_options(${target} PRIVATE -Wl,--no-undefined)
        if(ANDROID)
            # loaded into another app: its own C++ runtime, only the VST3 entry points exported, no debug info
            target_link_options(${target} PRIVATE -static-libstdc++ -Wl,--exclude-libs,ALL -s)
        endif()
    endif()
endfunction()
