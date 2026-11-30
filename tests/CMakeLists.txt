find_package(GTest QUIET)
if(NOT GTest_FOUND)
  include(FetchContent)
  FetchContent_Declare(googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.15.2
    GIT_SHALLOW TRUE)
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(googletest)
endif()

include(GoogleTest)

add_executable(hekate_tests test_hekate.cpp)
target_link_libraries(hekate_tests PRIVATE hekate::hekate GTest::gtest_main)
target_compile_options(hekate_tests PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic>
  $<$<CXX_COMPILER_ID:MSVC>:/W4 /permissive- /utf-8>)
set_target_properties(hekate_tests PROPERTIES
  COMPILE_WARNING_AS_ERROR ${HEKATE_WARNINGS_AS_ERRORS})
gtest_discover_tests(hekate_tests)
