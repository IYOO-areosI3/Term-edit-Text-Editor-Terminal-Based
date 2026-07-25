cmake_minimum_required(VERSION 3.10)
project(termedit CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O2")

add_executable(termedit
    src/main.cpp
    src/terminal.cpp
    src/document.cpp
    src/input.cpp
    src/editor.cpp
)
target_include_directories(termedit PRIVATE include)
target_compile_options(termedit PRIVATE -Wall -Wextra)
