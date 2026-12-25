find_package(GTest REQUIRED)
include(GoogleTest)

add_executable(rsnr_tests
  build_test.cpp
  json_test.cpp
  report_test.cpp
  run_test.cpp
  scan_test.cpp)
target_link_libraries(rsnr_tests PRIVATE rsnr GTest::gtest_main)
target_compile_definitions(rsnr_tests PRIVATE
  RSNR_PROGRAM="$<TARGET_FILE:rsneverran>"
  RSNR_CMAKE="${CMAKE_COMMAND}"
  RSNR_CXX="${CMAKE_CXX_COMPILER}")
add_dependencies(rsnr_tests rsneverran)

# Catch2 is only needed by one group of tests. They fail, not skip, when CI
# asks for them and it is missing.
option(RSNR_REQUIRE_CATCH2 "Fail when Catch2 is not installed" OFF)
find_package(Catch2 3 QUIET)
if(Catch2_FOUND OR RSNR_REQUIRE_CATCH2)
  target_compile_definitions(rsnr_tests PRIVATE RSNR_HAVE_CATCH2)
endif()

gtest_discover_tests(rsnr_tests DISCOVERY_TIMEOUT 30)
