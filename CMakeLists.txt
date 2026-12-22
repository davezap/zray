# For building without Visual Studio's project file, on any system with a C++20 compiler and SDL3.
#   cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --config Release
# Run it from this folder, so it finds world.json and textures/:   ./build/zray
cmake_minimum_required(VERSION 3.20)
project(zray CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(SDL3 REQUIRED CONFIG)
find_package(Threads REQUIRED)

add_executable(zray Main.cpp engine.cpp model.cpp)
target_link_libraries(zray PRIVATE SDL3::SDL3 Threads::Threads)
if(MSVC)
  target_compile_options(zray PRIVATE /permissive-)
endif()
# No processor flags are needed: AVX2 is used only if the machine has it. See PORTABILITY.md.
