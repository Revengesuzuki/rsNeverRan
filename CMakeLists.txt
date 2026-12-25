cmake_minimum_required(VERSION 3.20)
project(rsNeverRan LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(WIN32)
  message(FATAL_ERROR "rsNeverRan does not run on Windows yet")
endif()
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(RSNR_TESTS "Build the tests (needs GoogleTest)" ${PROJECT_IS_TOP_LEVEL})

add_library(rsnr STATIC
  src/buildfiles.cpp
  src/json.cpp
  src/record.cpp
  src/report.cpp
  src/scan.cpp
  src/util.cpp)
target_include_directories(rsnr PUBLIC src)
target_compile_options(rsnr PRIVATE -Wall -Wextra -Wpedantic -Wconversion)

add_executable(rsneverran src/main.cpp)
target_link_libraries(rsneverran PRIVATE rsnr)
target_compile_options(rsneverran PRIVATE -Wall -Wextra -Wpedantic -Wconversion)

if(RSNR_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

include(GNUInstallDirs)
install(TARGETS rsneverran RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
