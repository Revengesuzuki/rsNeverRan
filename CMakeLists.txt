cmake_minimum_required(VERSION 3.20)
project(rsNeverRan LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(RSNR_TESTS "Build the tests (needs GoogleTest)" ${PROJECT_IS_TOP_LEVEL})

if(MSVC)
  # Without the warnings about shadowed names, which the others do not give either.
  set(RSNR_WARNINGS /W4 /permissive- /utf-8 /wd4456 /wd4457 /wd4458 /wd4459)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
else()
  set(RSNR_WARNINGS -Wall -Wextra -Wpedantic -Wconversion)
endif()

add_library(rsnr STATIC
  src/build_make.cpp
  src/build_ninja.cpp
  src/build_vs.cpp
  src/buildfiles.cpp
  src/coverage.cpp
  src/json.cpp
  src/pytest.cpp
  src/python.cpp
  src/python_tests.cpp
  src/record.cpp
  src/report.cpp
  src/results.cpp
  $<IF:$<PLATFORM_ID:Windows>,src/run_windows.cpp,src/run_posix.cpp>
  src/scan.cpp
  src/util.cpp)
target_include_directories(rsnr PUBLIC src)
target_compile_options(rsnr PRIVATE ${RSNR_WARNINGS})

add_executable(rsneverran src/main.cpp $<$<BOOL:${MSVC}>:src/utf8.manifest>)
target_link_libraries(rsneverran PRIVATE rsnr)
target_compile_options(rsneverran PRIVATE ${RSNR_WARNINGS})

if(RSNR_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

include(GNUInstallDirs)
install(TARGETS rsneverran RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
