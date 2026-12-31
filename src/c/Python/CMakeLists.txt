################################################################################
# Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
# All rights reserved.
#
# Redistribution and use in source and binary forms, with or without
# modification, are permitted under the terms of the BSD 3-Clause License.
# See the LICENSE file in the project root for full license text.
################################################################################

# The nanobind extension module behind the direct5d Python package.
#
# Built two ways:
#   - by scikit-build-core (pip install / pip wheel), which installs the module
#     and the shader sources into the direct5d package; and
#   - directly with CMake (-DBUILD_PYTHON=ON) for development and CI, where the
#     shader sources are copied next to the module so that it can be used
#     straight from the build tree (see scripts/benchmark.py --build-dir).

find_package(Python 3.9 COMPONENTS Interpreter Development.Module REQUIRED)

# Prefer a nanobind that is installed for this interpreter (scikit-build-core
# puts one in its build environment); otherwise fetch the pinned release.
if(NOT COMMAND nanobind_add_module)
    execute_process(
        COMMAND "${Python_EXECUTABLE}" -m nanobind --cmake_dir
        OUTPUT_VARIABLE D3D_NANOBIND_CMAKE_DIR
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE D3D_NANOBIND_QUERY_RESULT
    )
    if(D3D_NANOBIND_QUERY_RESULT EQUAL 0 AND EXISTS "${D3D_NANOBIND_CMAKE_DIR}")
        find_package(nanobind 2.5 CONFIG QUIET PATHS "${D3D_NANOBIND_CMAKE_DIR}" NO_DEFAULT_PATH)
    endif()
endif()

if(NOT COMMAND nanobind_add_module)
    message(STATUS "nanobind not found for ${Python_EXECUTABLE}; fetching nanobind v2.5.0 via FetchContent")
    include(FetchContent)
    # A shallow clone of the tag rather than GitHub's source tarball: the
    # tarball leaves out the ext/robin_map submodule that nanobind needs.
    FetchContent_Declare(
        nanobind
        GIT_REPOSITORY https://github.com/wjakob/nanobind.git
        GIT_TAG v2.5.0
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(nanobind)
endif()

nanobind_add_module(_direct5d PyDirect5D.cpp)

target_link_libraries(_direct5d PRIVATE D3dLib)

target_compile_definitions(_direct5d PRIVATE
    $<$<CONFIG:Debug>:_DEBUG>
    $<$<CONFIG:Release>:NDEBUG>
)

# The renderer loads its shaders from a folder named Shaders (the name is fixed
# by the renderer, and case matters on Linux)
add_custom_command(TARGET _direct5d POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
    ${Shaders_DIR}
    $<TARGET_FILE_DIR:_direct5d>/Shaders
)

# Wheel layout: direct5d/_direct5d.<ext> and direct5d/Shaders/
install(TARGETS _direct5d LIBRARY DESTINATION direct5d COMPONENT python)
install(DIRECTORY ${Shaders_DIR}/ DESTINATION direct5d/Shaders COMPONENT python)
