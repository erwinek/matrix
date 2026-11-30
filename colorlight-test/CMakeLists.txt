cmake_minimum_required(VERSION 3.13)
project(colorlight_test CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(GRAPHICSMAGICK REQUIRED GraphicsMagick++>=1.3.35)
find_package(Threads REQUIRED)

add_executable(cltest cltest.cpp colorlight.cpp)
target_compile_options(cltest PRIVATE -Wall -Wextra ${GRAPHICSMAGICK_CFLAGS_OTHER})
target_include_directories(cltest PRIVATE ${GRAPHICSMAGICK_INCLUDE_DIRS})
target_link_libraries(cltest PRIVATE ${GRAPHICSMAGICK_LIBRARIES} Threads::Threads)
