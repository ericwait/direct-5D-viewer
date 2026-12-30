set(D3dLib_SOURCES
    ${D3d_DIR}/Camera.cpp
    ${D3d_DIR}/DepthTarget.cpp
    ${D3d_DIR}/EigenToFromDirectX.cpp
    ${D3d_DIR}/Initialization.cpp
    ${D3d_DIR}/Material.cpp
    ${D3d_DIR}/MaterialParams.cpp
    ${D3d_DIR}/MeshPrimitive.cpp
    ${D3d_DIR}/MessageProcessor.cpp
    ${D3d_DIR}/Renderer.cpp
    ${D3d_DIR}/RenderTarget.cpp
    ${D3d_DIR}/SceneNode.cpp
    ${D3d_DIR}/TextRenderer.cpp
    ${D3d_DIR}/Texture.cpp
    ${D3d_DIR}/TextureLightingObj.cpp
    ${D3d_DIR}/VertexLayouts.cpp
    ${D3d_DIR}/VolumeInfo.cpp
)
set(Global_SOURCES
    ${Global_DIR}/ModuleInfo.cpp
    ${Global_DIR}/WidgetData.cpp
)
set(Messages_SOURCES
    ${Messages_DIR}/AnimMessages.cpp
    ${Messages_DIR}/ErrorMsg.cpp
    ${Messages_DIR}/LoadData.cpp
    ${Messages_DIR}/LoadMessages.cpp
    ${Messages_DIR}/MessageHelpers.cpp
    ${Messages_DIR}/MessageQueue.cpp
    ${Messages_DIR}/QueuePolygon.cpp
    ${Messages_DIR}/RenderMessages.cpp
    ${Messages_DIR}/ReturnQueue.cpp
    ${Messages_DIR}/ViewMessages.cpp
    ${Messages_DIR}/ViewerGlobals.cpp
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
add_library(D3dLib STATIC ${D3dLib_SOURCES} ${Global_SOURCES} ${Messages_SOURCES})

# Include directories
target_include_directories(D3dLib PUBLIC 
    ${D3d_DIR}
    ${Global_DIR}
    ${Messages_DIR}
)

# Link necessary libraries
target_link_libraries(D3dLib d3dcompiler d3d11 Eigen3::Eigen)

# Set compile options
target_compile_definitions(D3dLib PRIVATE
    $<$<CONFIG:Debug>:_DEBUG>
    $<$<CONFIG:Release>:NDEBUG>
)
