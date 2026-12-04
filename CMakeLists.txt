cmake_minimum_required(VERSION 3.20)
project(tf VERSION 1.4.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT DEFINED CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

add_executable(tf
  src/main.cpp
  src/cli.cpp
  src/codec.cpp
  src/byteio.cpp
  src/line_reader.cpp
  src/line_writer.cpp
  src/source.cpp
  src/fs_win.cpp
  src/lock_win.cpp
  src/atomic_win.cpp
  src/editor.cpp
)

target_compile_definitions(tf PRIVATE UNICODE _UNICODE)

target_compile_options(tf PRIVATE
  $<$<CXX_COMPILER_ID:MSVC>:/W4 /permissive- /utf-8 /EHsc /Zc:__cplusplus>
)

set_property(TARGET tf PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# CoCreateGuid / StringFromGUID2 用于安全生成同目录临时文件名。
target_link_libraries(tf PRIVATE ole32)
