cmake_minimum_required(VERSION 3.20)
project(CXEmulatorHello LANGUAGES CXX)

add_executable(hello hello.cpp)
target_compile_features(hello PRIVATE cxx_std_17)

# On Linux this produces a self-contained ELF guest for CXEmulator.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(hello PRIVATE -static)
endif()

# Explicit Apple Silicon guest, including when configuring on an Intel Mac.
# Its libc++/libSystem imports are handled by xxemul's Darwin import shims.
if(APPLE)
    add_executable(hello-macos-arm64 hello.cpp)
    set_target_properties(hello-macos-arm64 PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED YES
        CXX_EXTENSIONS NO
        OSX_ARCHITECTURES arm64)
    target_compile_options(hello-macos-arm64 PRIVATE -O0 -g)
endif()
