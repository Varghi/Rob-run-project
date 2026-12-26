cmake_minimum_required(VERSION 3.20)
project(robrun_cheat C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/out")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/out")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/out")

add_executable(injector
    inj/injector.cpp
)
target_include_directories(injector PRIVATE common)
target_compile_definitions(injector PRIVATE NOMINMAX UNICODE _UNICODE)
target_compile_options(injector PRIVATE /W4 /EHsc)
target_link_libraries(injector PRIVATE user32)

add_library(rb_payload SHARED
    inj/rb_payload.cpp
)
target_include_directories(rb_payload PRIVATE common)
target_compile_definitions(rb_payload PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    UNICODE
    _UNICODE
)
target_compile_options(rb_payload PRIVATE /W4 /Oi- /GS- /GR- /EHs-c-)
target_link_options(rb_payload PRIVATE
    /NODEFAULTLIB
    /ENTRY:RBEntry
    /SUBSYSTEM:WINDOWS
    /INCREMENTAL:NO
    /DYNAMICBASE
    /NXCOMPAT
)
target_link_libraries(rb_payload PRIVATE kernel32 user32)
set_target_properties(rb_payload PROPERTIES
    PREFIX ""
    OUTPUT_NAME "robrun_payload"
)

add_executable(robrun_client
    user/client.cpp
    user/snapshot.cpp
    user/overlay.cpp
    user/proc.cpp
    src/config.cpp
)
target_include_directories(robrun_client PRIVATE user src common)
target_compile_definitions(robrun_client PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    UNICODE
    _UNICODE
)
target_compile_options(robrun_client PRIVATE /W4 /EHsc)
target_link_libraries(robrun_client PRIVATE user32 gdi32)
set_target_properties(robrun_client PROPERTIES
    OUTPUT_NAME "robrun_client"
)
