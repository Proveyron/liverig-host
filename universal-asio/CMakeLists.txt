cmake_minimum_required(VERSION 3.22)
project(UniversalAsio LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

add_library(UniversalAsio SHARED
    src/AsioDriver.cpp
    src/DllMain.cpp
    src/UsbDevice.cpp
    src/UsbEngine.cpp
    src/Config.cpp)

target_include_directories(UniversalAsio PRIVATE src include)
target_compile_definitions(UniversalAsio PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_link_libraries(UniversalAsio PRIVATE
    winusb setupapi ole32 uuid advapi32 user32 shell32)
set_target_properties(UniversalAsio PROPERTIES
    OUTPUT_NAME "UniversalAsio64"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    LINK_FLAGS "/DEF:\"${CMAKE_CURRENT_SOURCE_DIR}/UniversalAsio.def\"")

add_executable(UniversalAsioPanel WIN32
    src/Panel.cpp
    src/UsbDevice.cpp
    src/Config.cpp)

target_include_directories(UniversalAsioPanel PRIVATE src include)
target_compile_definitions(UniversalAsioPanel PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_link_libraries(UniversalAsioPanel PRIVATE
    winusb setupapi comctl32 user32 advapi32)
set_target_properties(UniversalAsioPanel PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

add_executable(UsbDescriptorTest tests/usb_descriptors_test.cpp)
target_include_directories(UsbDescriptorTest PRIVATE src)
target_compile_definitions(UsbDescriptorTest PRIVATE _CRT_SECURE_NO_WARNINGS)
set_target_properties(UsbDescriptorTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

add_executable(AsioComTest tests/com_test.cpp)
target_include_directories(AsioComTest PRIVATE include)
target_compile_definitions(AsioComTest PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(AsioComTest PRIVATE ole32 uuid)
set_target_properties(AsioComTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

enable_testing()
add_test(NAME usb_descriptors COMMAND UsbDescriptorTest)

add_custom_command(TARGET UniversalAsio POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:UniversalAsioPanel>"
            "$<TARGET_FILE_DIR:UniversalAsio>/UniversalAsioPanel.exe"
    COMMENT "Copying the ASIO panel next to the driver")
