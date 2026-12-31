set(D3dLib_SOURCES
    ${D3dLib_DIR}/D3d/Camera.cpp
    ${D3dLib_DIR}/D3d/DepthTarget.cpp
    ${D3dLib_DIR}/D3d/Material.cpp
    ${D3dLib_DIR}/D3d/MaterialParams.cpp
    ${D3dLib_DIR}/D3d/MeshPrimitive.cpp
    ${D3dLib_DIR}/D3d/Renderer.cpp
    ${D3dLib_DIR}/D3d/RenderTarget.cpp
    ${D3dLib_DIR}/D3d/SceneNode.cpp
    ${D3dLib_DIR}/D3d/TextRenderer.cpp
    ${D3dLib_DIR}/D3d/Texture.cpp
    ${D3dLib_DIR}/D3d/TextureLightingObj.cpp
    ${D3dLib_DIR}/D3d/VertexLayouts.cpp
    ${D3dLib_DIR}/D3d/VolumeInfo.cpp
)
# The render hardware interface: the only sources that touch a graphics API.
# Exactly one backend is compiled in, and it defines createDefaultGpuDevice().
if(WIN32)
    set(Rhi_SOURCES
        ${D3dLib_DIR}/Rhi/Dx11Device.cpp
    )
elseif(APPLE)
    set(Rhi_SOURCES
        ${D3dLib_DIR}/Rhi/MetalDevice.mm
    )
    set_source_files_properties(${D3dLib_DIR}/Rhi/MetalDevice.mm PROPERTIES
        COMPILE_FLAGS "-fobjc-arc"
    )
else()
    # Linux (and other Unix): Vulkan, with GLSL compiled to SPIR-V at run time
    # by shaderc. Both are optional: a machine without the Vulkan and shaderc
    # development files still builds, with the stand-in NullDevice.
    set(D3D_USE_VULKAN OFF)
    if(UNIX AND NOT APPLE)
        find_package(Vulkan QUIET)
        # The shared library first: it is self-contained, whereas the
        # "combined" static archive that some distributions (Ubuntu) ship
        # leaves out glslang and SPIRV-Tools and does not link on its own.
        find_library(SHADERC_LIB NAMES shaderc_shared shaderc shaderc_combined)
        find_path(SHADERC_INCLUDE shaderc/shaderc.hpp)

        if(Vulkan_FOUND AND SHADERC_LIB AND SHADERC_INCLUDE)
            # Only use a shaderc that actually links
            include(CheckCXXSourceCompiles)
            find_package(Threads REQUIRED)
            set(CMAKE_REQUIRED_INCLUDES ${SHADERC_INCLUDE})
            set(CMAKE_REQUIRED_LIBRARIES ${SHADERC_LIB} Threads::Threads)
            check_cxx_source_compiles("
                #include <shaderc/shaderc.hpp>
                int main() { shaderc::Compiler compiler; return compiler.IsValid() ? 0 : 1; }
                " D3D_SHADERC_LINKS)
            unset(CMAKE_REQUIRED_INCLUDES)
            unset(CMAKE_REQUIRED_LIBRARIES)

            if(D3D_SHADERC_LINKS)
                set(D3D_USE_VULKAN ON)
            endif()
        endif()
    endif()

    if(D3D_USE_VULKAN)
        message(STATUS "GPU backend: Vulkan (${Vulkan_LIBRARIES}; shaderc: ${SHADERC_LIB})")
        set(Rhi_SOURCES
            ${D3dLib_DIR}/Rhi/VulkanDevice.cpp
        )
    else()
        message(STATUS "GPU backend: none (Vulkan and shaderc development files were not both found); using NullDevice")
        set(Rhi_SOURCES
            ${D3dLib_DIR}/Rhi/NullDevice.cpp
        )
    endif()
endif()
set(Global_SOURCES
    ${D3dLib_DIR}/Global/ViewerContext.cpp
    ${D3dLib_DIR}/Global/WidgetData.cpp
)
set(Messages_SOURCES
    ${D3dLib_DIR}/Messages/AnimMessages.cpp
    ${D3dLib_DIR}/Messages/ErrorMsg.cpp
    ${D3dLib_DIR}/Messages/LoadData.cpp
    ${D3dLib_DIR}/Messages/LoadMessages.cpp
    ${D3dLib_DIR}/Messages/MessageHelpers.cpp
    ${D3dLib_DIR}/Messages/MessageQueue.cpp
    ${D3dLib_DIR}/Messages/QueuePolygon.cpp
    ${D3dLib_DIR}/Messages/RenderMessages.cpp
    ${D3dLib_DIR}/Messages/ReturnQueue.cpp
    ${D3dLib_DIR}/Messages/ViewMessages.cpp
)

find_package(Eigen3 3.4 CONFIG QUIET)
if(NOT Eigen3_FOUND)
    message(STATUS "Eigen3 3.4 not found via find_package; fetching header-only Eigen 3.4.0 via FetchContent")
    include(FetchContent)
    FetchContent_Declare(
        Eigen3
        URL https://gitlab.com/libeigen/eigen/-/archive/3.4.0/eigen-3.4.0.tar.gz
        URL_HASH SHA256=8586084f71f9bde545ee7fa6d00288b264a2b7ac3607b974e54d13e7162c1c72
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR Eigen
    )
    FetchContent_MakeAvailable(Eigen3)
    if(NOT TARGET Eigen3::Eigen)
        add_library(Eigen3::Eigen INTERFACE IMPORTED)
        set_target_properties(Eigen3::Eigen PROPERTIES
            INTERFACE_INCLUDE_DIRECTORIES "${eigen3_SOURCE_DIR}"
        )
    endif()
endif()

# Library sources
add_library(D3dLib STATIC ${D3dLib_SOURCES} ${Rhi_SOURCES} ${Global_SOURCES} ${Messages_SOURCES})

# Include directories
target_include_directories(D3dLib PUBLIC 
    ${D3dLib_DIR}
    ${Thirdparty_DIR}
)

# Needed to link the static library into shared ones (e.g. Python extension
# modules) on macOS and Linux
set_target_properties(D3dLib PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Link necessary libraries. On Windows the GPU backend names its own system
# libraries (see Rhi/Dx11Device.cpp), so none are listed here.
find_package(Threads REQUIRED)
target_link_libraries(D3dLib PUBLIC Eigen3::Eigen Threads::Threads)

if(APPLE)
    # CoreGraphics must be loaded for MTLCreateSystemDefaultDevice() to find a
    # device in a plain command-line process
    target_link_libraries(D3dLib PUBLIC
        "-framework Metal"
        "-framework QuartzCore"
        "-framework Foundation"
        "-framework CoreGraphics"
    )
endif()

if(D3D_USE_VULKAN)
    # PUBLIC so that everything linking D3dLib can tell the backend is there
    target_compile_definitions(D3dLib PUBLIC DIRECT5D_HAS_VULKAN)
    target_include_directories(D3dLib PRIVATE ${SHADERC_INCLUDE})
    target_link_libraries(D3dLib PUBLIC Vulkan::Vulkan ${SHADERC_LIB})
endif()

# Set compile options
target_compile_definitions(D3dLib PRIVATE
    $<$<CONFIG:Debug>:_DEBUG>
    $<$<CONFIG:Release>:NDEBUG>
)
