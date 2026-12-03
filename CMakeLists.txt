cmake_minimum_required(VERSION 3.25)

# Refuse in-source builds: they would overwrite the hand-written Makefile
# in the source tree (and litter it with build files). Build with
# `make` (uses build/<type>/) or `cmake -B build`.
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_CURRENT_BINARY_DIR)
  message(FATAL_ERROR
    "In-source builds are not allowed; they would overwrite the project "
    "Makefile. Use 'make' or 'cmake -B build', then remove the "
    "CMakeCache.txt and CMakeFiles/ that this attempt created.")
endif()

project(hekate VERSION 0.2.0 LANGUAGES CXX
  DESCRIPTION "Header-only C++23 command-line parser with nested sub-commands")

option(HEKATE_ENABLE_TESTS    "Build the tests"    ${PROJECT_IS_TOP_LEVEL})
option(HEKATE_ENABLE_EXAMPLES "Build the examples" ${PROJECT_IS_TOP_LEVEL})
option(HEKATE_ENABLE_DOCS     "Build the docs"     OFF)
option(HEKATE_WARNINGS_AS_ERRORS "Treat warnings in examples/tests as errors" OFF)

include(GNUInstallDirs)

# Header-only library target: link with hekate::hekate
add_library(hekate INTERFACE)
add_library(hekate::hekate ALIAS hekate)
target_include_directories(hekate INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(hekate INTERFACE cxx_std_23)

if(PROJECT_IS_TOP_LEVEL)
  set(CMAKE_CXX_EXTENSIONS OFF)
  set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

if(HEKATE_ENABLE_EXAMPLES)
  add_subdirectory(examples)
endif()

if(HEKATE_ENABLE_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(HEKATE_ENABLE_DOCS)
  add_subdirectory(docs)
endif()

# Install + find_package(hekate) support
include(CMakePackageConfigHelpers)
install(TARGETS hekate EXPORT hekateTargets)
install(DIRECTORY include/hekate DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT hekateTargets NAMESPACE hekate::
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/hekate)
write_basic_package_version_file(
  ${CMAKE_CURRENT_BINARY_DIR}/hekateConfigVersion.cmake
  COMPATIBILITY SameMinorVersion ARCH_INDEPENDENT)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/hekateConfig.cmake
  "include(\${CMAKE_CURRENT_LIST_DIR}/hekateTargets.cmake)\n")
install(FILES
  ${CMAKE_CURRENT_BINARY_DIR}/hekateConfig.cmake
  ${CMAKE_CURRENT_BINARY_DIR}/hekateConfigVersion.cmake
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/hekate)
