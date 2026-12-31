find_package(GTest REQUIRED)
include(GoogleTest)

add_executable(rsnr_tests
  build_test.cpp
  coverage_test.cpp
  json_test.cpp
  pytest_test.cpp
  python_test.cpp
  report_test.cpp
  results_test.cpp
  run_test.cpp
  scan_test.cpp
  $<$<BOOL:${MSVC}>:../src/utf8.manifest>)
target_link_libraries(rsnr_tests PRIVATE rsnr GTest::gtest_main)
target_compile_definitions(rsnr_tests PRIVATE
  RSNR_PROGRAM="$<TARGET_FILE:rsneverran>"
  RSNR_CMAKE="${CMAKE_COMMAND}"
  RSNR_CXX="${CMAKE_CXX_COMPILER}")
add_dependencies(rsnr_tests rsneverran)

# The test projects are built with Makefiles too, if there is a make for this compiler.
if(MSVC)
  set(RSNR_MAKEFILES "NMake Makefiles")
  find_program(RSNR_MAKE NAMES nmake)
elseif(WIN32)
  set(RSNR_MAKEFILES "MinGW Makefiles")
  find_program(RSNR_MAKE NAMES mingw32-make make)
else()
  set(RSNR_MAKEFILES "Unix Makefiles")
  find_program(RSNR_MAKE NAMES make gmake)
endif()

# make, Catch2, doctest and Boost are only needed by one group of tests each. They fail, not skip,
# when CI asks for them and one is missing.
option(RSNR_REQUIRE_ALL "Fail when one of them is not installed" OFF)
if(RSNR_MAKE OR RSNR_REQUIRE_ALL)
  target_compile_definitions(rsnr_tests PRIVATE RSNR_MAKEFILES="${RSNR_MAKEFILES}")
endif()
# And with Visual Studio's own generator, by the version of the developer prompt.
if(MSVC)
  set(RSNR_VS_16 "Visual Studio 16 2019")
  set(RSNR_VS_17 "Visual Studio 17 2022")
  set(RSNR_VS_18 "Visual Studio 18 2026")
  string(REGEX REPLACE "\\..*" "" RSNR_VS "$ENV{VisualStudioVersion}")
  set(RSNR_VS "${RSNR_VS_${RSNR_VS}}")
  if(RSNR_VS)
    target_compile_definitions(rsnr_tests PRIVATE RSNR_VISUAL_STUDIO="${RSNR_VS}")
  elseif(RSNR_REQUIRE_ALL)
    message(FATAL_ERROR "Unknown Visual Studio version \"$ENV{VisualStudioVersion}\"")
  endif()
endif()
find_package(Catch2 3 QUIET)
if(Catch2_FOUND OR RSNR_REQUIRE_ALL)
  target_compile_definitions(rsnr_tests PRIVATE RSNR_HAVE_CATCH2)
endif()
find_package(doctest QUIET)
if(doctest_FOUND OR RSNR_REQUIRE_ALL)
  target_compile_definitions(rsnr_tests PRIVATE RSNR_HAVE_DOCTEST)
endif()
if(POLICY CMP0167)
  cmake_policy(SET CMP0167 NEW)
endif()
find_package(Boost QUIET)
if(Boost_FOUND OR RSNR_REQUIRE_ALL)
  target_compile_definitions(rsnr_tests PRIVATE RSNR_HAVE_BOOST)
endif()

gtest_discover_tests(rsnr_tests DISCOVERY_TIMEOUT 30)
