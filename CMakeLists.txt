cmake_minimum_required(VERSION 3.16)
project(MARC LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

add_executable(marc main.cpp)
target_link_libraries(marc PRIVATE Threads::Threads)

if(MSVC)
  target_compile_options(marc PRIVATE /O2 /W4)
else()
  target_compile_options(marc PRIVATE -O3 -Wall -Wextra -Wpedantic)
endif()
