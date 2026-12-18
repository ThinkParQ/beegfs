# # Build Configuration Settings Overview
#
# Pass to cmake when configuring using -D, e.g. cmake .. -DKEY=VALUE.
# The settings are cached, e.g. it is not needed to set them again on rerunning cmake .. .
#
# Custom settings:
#
# * BEEGFS_VERSION (default: "")
#   Manually set BeeGFS version. Autodetected from git if not set.
# * BEEGFS_NVFS (default: 0)
#   Build with NVFS support.
# * ENABLE_TESTING (default: 1)
#   Builds the unit tests and gtest, and defines test targets (test-*).
# * ENABLE_TIDY (default: 0)
#   Adds tidy-* targets that run clang tidy on the source files. Implies CMAKE_DISABLE_PRECOMPILE_HEADERS=1
#   as clang-tidy doesn't work with gcc precompiled headers.
# * INSTALL_SYSTEMD_UNITS (default: 0)
#   Installs the systemd unit files when running the install target. The setting is meant for
#   developers that might want to install a component on their system and use these. The package
#   builds deal with that themselves instead as they need to put the unit files to different
#   locations.
#
# Useful builtin settings:
#
# * CMAKE_BUILD_TYPE (default: "RelWithDebInfo")
#   Sets the build profile. Supported values are "Debug", "Release", "RelWithDebInfo", and
#   "Coverage". Note that our package builds need a release build with debug info, which needs
#   "RelWithDebInfo". "Release" does not add debug info to the binaries. "Coverage" instruments the
#   binaries for gcov/lcov; it is used by the code-coverage CI workflow.
# * CMAKE_COMPILE_WARNING_AS_ERROR (default: 0)
#   Treat compiler warnings as errors. Natively supported from CMake 3.24 on and emulated
#   (via -Werror) on older versions.
# * CMAKE_DISABLE_PRECOMPILE_HEADERS (default: 0)
#   Disable precompiled headers.
# * CMAKE_INSTALL_PREFIX (default: "/")
#   Where to install the files when running the install target. 

cmake_minimum_required(VERSION 3.16)

project(BeeGFS
  LANGUAGES CXX
)

find_package(PkgConfig REQUIRED)

# Determine BeeGFS version

set(BEEGFS_VERSION "" CACHE STRING "BeeGFS version")

if(NOT BEEGFS_VERSION)
  execute_process(
    COMMAND git describe --tags --match *.* --abbrev=10
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE BEEGFS_VERSION_FROM_GIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
  )
  if(NOT BEEGFS_VERSION_FROM_GIT)
    message(FATAL_ERROR "Cannot determine BeeGFS version. Specify with `cmake -DBEEGFS_VERSION=...`")
  endif()

  set(BEEGFS_VERSION "${BEEGFS_VERSION_FROM_GIT}" CACHE STRING "BeeGFS version" FORCE)
endif()

# Default compiler and linker settings

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Check configuration and default to RelWithDebInfo if not set / empty. Ignore in case of multi-config
# generators.
if(NOT CMAKE_CONFIGURATION_TYPES)
  set(VALID_BUILD_TYPES "Debug" "Release" "RelWithDebInfo" "Coverage")
  if(CMAKE_BUILD_TYPE STREQUAL "")
    set(CMAKE_BUILD_TYPE "RelWithDebInfo" CACHE STRING "Build type" FORCE)
  elseif(NOT CMAKE_BUILD_TYPE IN_LIST VALID_BUILD_TYPES)
    message(FATAL_ERROR "Invalid configuration CMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}, valid are ${VALID_BUILD_TYPES}")
  endif()
  message(STATUS "Using configuration CMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}")
endif()

# CMake only consumes CMAKE_COMPILE_WARNING_AS_ERROR from version 3.24 on; older versions ignore it
# silently. Emulate it there so requesting it (e.g. in CI) works with every CMake we support.
if(CMAKE_COMPILE_WARNING_AS_ERROR AND CMAKE_VERSION VERSION_LESS 3.24)
  add_compile_options(-Werror)
endif()

# Clear the default build flags so all flags are managed below
set(CMAKE_CXX_FLAGS_DEBUG "")
set(CMAKE_CXX_FLAGS_RELEASE "")
set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "")
set(CMAKE_CXX_FLAGS_COVERAGE "")

add_compile_options(
  -fno-strict-aliasing
  -fmessage-length=0
  -Wall
  -Wextra
  -Wunused-variable
  -Woverloaded-virtual
  -Wno-unused-parameter
  -Wuninitialized
  -Wno-missing-field-initializers
  -Winvalid-pch

  $<$<CONFIG:Debug>:-O1>
  $<$<CONFIG:Debug>:-ggdb3>

  $<$<CONFIG:Release>:-O3>

  $<$<CONFIG:RelWithDebInfo>:-O3>
  $<$<CONFIG:RelWithDebInfo>:-ggdb3>

  $<$<CONFIG:Coverage>:-O1>
  $<$<CONFIG:Coverage>:-fno-inline>
  $<$<CONFIG:Coverage>:--coverage>
)

add_link_options(
  -rdynamic
  -Wl,--build-id

  $<$<CONFIG:Debug>:-Og>

  $<$<CONFIG:Release>:-O3>

  $<$<CONFIG:RelWithDebInfo>:-O3>

  $<$<CONFIG:Coverage>:-O1>
  $<$<CONFIG:Coverage>:--coverage>
)

add_compile_definitions(
  BEEGFS_VERSION="${BEEGFS_VERSION}"
  _LARGEFILE64_SOURCE
  _FILE_OFFSET_BITS=64
  $<$<CONFIG:Debug>:BEEGFS_DEBUG=1>
  $<$<CONFIG:Debug>:_FORTIFY_SOURCE=2>
  $<$<CONFIG:Debug>:DEBUG_BACKTRACE=1>
  $<$<CONFIG:Debug>:DEBUG_MUTEX_LOCKING=1>
  $<$<CONFIG:Debug>:DEBUG_REFCOUNT=1>
  $<$<CONFIG:Debug>:LOG_DEBUG_MESSAGES=1>
)


option(BEEGFS_NVFS "Build with NVFS" OFF)
if(BEEGFS_NVFS)
  add_compile_definitions(BEEGFS_NVFS=1)
  message(STATUS "Building with NVFS support")
endif()

set(CMAKE_INSTALL_RPATH "$ORIGIN/../lib")

# Test settings

option(ENABLE_TESTING "Build unit tests and define test targets" ON)

if(ENABLE_TESTING)
  enable_testing()
  # Don't add gtest/gmock to our install target (gmock's install is gated by the same option).
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  add_subdirectory("thirdparty/source/gtest" EXCLUDE_FROM_ALL)

  # Suppress warnings from gtest and gmock builds
  foreach(target gtest gmock gtest_main gmock_main)
    if(TARGET ${target})
      target_compile_options(${target} PRIVATE -w)
    endif()
  endforeach()
endif()

# Install settings

# Override the install path prefix default if not by the user (would otherwise default to /usr/local).
# The install path prefix should be used for the actual, final installation path. For a staged
# installation like package builds, DESTDIR on running the install target should be set instead
# (which also affects the systemd unit paths below).
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
  set(CMAKE_INSTALL_PREFIX "/" CACHE PATH "Installation path prefix" FORCE)
endif()
message(STATUS "Using install prefix ${CMAKE_INSTALL_PREFIX}")

# Install systemd units in their intended location if set. By default we don't to allow package
# builds to do it themselves to different locations. Note that these are installed to absolute paths
# and not affected by CMAKE_INSTALL_PREFIX.
option(INSTALL_SYSTEMD_UNITS "Install systemd units" OFF)
if(INSTALL_SYSTEMD_UNITS)
  pkg_check_modules(SYSTEMD REQUIRED systemd)
  pkg_get_variable(SYSTEMD_UNIT_DIR systemd systemdsystemunitdir)
endif()

# Clang Tidy

option(ENABLE_TIDY "Enable clang-tidy and add tidy-* targets" OFF)

if(ENABLE_TIDY)
  # Pin to clang-tidy 21. The set of checks and their exact diagnostics depend
  # on the clang-tidy version, so require it explicitly to keep local and CI
  # results in sync.
  find_program(CLANG_TIDY NAMES run-clang-tidy-21 run-clang-tidy REQUIRED)
  find_program(CLANG_TIDY_BINARY NAMES clang-tidy-21 REQUIRED)

  set(CMAKE_DISABLE_PRECOMPILE_HEADERS 1)
  message(STATUS "Disabling precompiled headers for clang-tidy support")

  # Convenience target to run all tidy targets
  add_custom_target(tidy)
endif()

# Add a tidy-${target} target. Pass all the files to check with clang tidy after the target argument
# (go into ${ARGN})
function(add_tidy_target target)
  if(ENABLE_TIDY)
    add_custom_target(tidy-${target}
      COMMAND "${CLANG_TIDY}"
        -p "${CMAKE_BINARY_DIR}"
        -clang-tidy-binary "${CLANG_TIDY_BINARY}"
        -quiet
        ${ARGN}
      DEPENDS ${target}
    )

    add_dependencies(tidy tidy-${target})
  endif()
endfunction()

# Define subdirectories with projects

add_subdirectory("beeond")
add_subdirectory("codegen")
add_subdirectory("common")
add_subdirectory("event_listener")
add_subdirectory("fsck")
add_subdirectory("meta")
add_subdirectory("mon")
add_subdirectory("storage")
