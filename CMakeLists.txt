cmake_minimum_required(VERSION 3.22)

# Setup vcpkg script with CMake when VCPKG_ROOT is configured (must precede project())
if(NOT DEFINED VCPKG_TARGET_TRIPLET AND DEFINED ENV{VCPKG_DEFAULT_TRIPLET} AND NOT "$ENV{VCPKG_DEFAULT_TRIPLET}" STREQUAL "")
    set(VCPKG_TARGET_TRIPLET "$ENV{VCPKG_DEFAULT_TRIPLET}" CACHE STRING "Vcpkg target triplet (defaults to $ENV{VCPKG_DEFAULT_TRIPLET})")
endif()
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE AND DEFINED ENV{VCPKG_ROOT} AND EXISTS "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake")
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" CACHE STRING "vcpkg toolchain file")
endif()

# Set project name and specify supported languages
project(d3dViewer LANGUAGES C CXX VERSION 0.1.0)

# The Metal backend and the Cocoa window are Objective-C++
if(APPLE)
    enable_language(OBJCXX)
endif()

# Set the C++ standard
set(CMAKE_CXX_STANDARD 20)  # Use 20 for C++20 or 17 for C++17
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)  # Ensure no compiler-specific extensions are used

# Set the output directories for libraries and executables
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

# Define build configurations. Single-config generators (Makefiles, Ninja)
# have no configuration list; they default to an optimized build instead.
get_property(D3D_IS_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(D3D_IS_MULTI_CONFIG)
    set(CMAKE_CONFIGURATION_TYPES "Debug;Release" CACHE STRING "" FORCE)
elseif(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type (Debug or Release)" FORCE)
endif()

# set(D3d_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/c/D3dLib/D3d)
# set(Global_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/c/D3dLib/Global)
# set(Messages_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/c/D3dLib/Messages)
# set(Shaders_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/c/D3dLib/Shaders)
set(D3dLib_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/c/D3dLib)
set(D3dWindow_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/c/D3dWindow)
set(Thirdparty_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/c/Thirdparty)
# Shader sources are copied next to the Mex/Standalone binaries by their post-build steps
set(Shaders_DIR ${D3dLib_DIR}/Shaders)

add_subdirectory(src/c/D3dLib)

# The standalone viewer needs a native window: Win32 or Cocoa
if(WIN32 OR APPLE)
    add_subdirectory(src/c/Standalone)
endif()

# Headless unit tests (CTest). include(CTest) defines BUILD_TESTING (default ON)
# and calls enable_testing().
include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

# Python bindings: the nanobind extension module behind the direct5d package
option(BUILD_PYTHON "Build Python nanobind extension module" OFF)
if(BUILD_PYTHON)
    add_subdirectory(src/c/Python)
endif()

find_package(Matlab)
if(Matlab_FOUND)
    add_subdirectory(src/c/Mex)
else()
    message(WARNING "Matlab not found, skipping src/c/Mex")
endif()
