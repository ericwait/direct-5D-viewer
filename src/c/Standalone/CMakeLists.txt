# The standalone viewer: a native window around D3dLib showing a demo volume.
# Win32 on Windows, Cocoa on macOS (the root CMakeLists skips other platforms).
if(WIN32)
    set(Window_SOURCES
        ${D3dWindow_DIR}/Initialization.cpp
        ${D3dWindow_DIR}/MessageProcessor.cpp
    )
elseif(APPLE)
    set(Window_SOURCES
        ${D3dWindow_DIR}/MacWindow.mm
    )
    set_source_files_properties(${D3dWindow_DIR}/MacWindow.mm PROPERTIES
        COMPILE_FLAGS "-fobjc-arc"
    )
endif()

# Create an executable from Standalone.cpp
add_executable(StandaloneApp Standalone.cpp ${Window_SOURCES})

# Include directories from the root CMakeLists.txt for headers
target_include_directories(StandaloneApp PRIVATE
    ${D3dLib_DIR}
    ${D3dWindow_DIR}
)

# The GPU backend inside D3dLib brings its own system libraries
target_link_libraries(StandaloneApp PRIVATE D3dLib)

if(WIN32)
    set_target_properties(StandaloneApp PROPERTIES
        WIN32_EXECUTABLE TRUE
    )
elseif(APPLE)
    target_link_libraries(StandaloneApp PRIVATE
        "-framework Cocoa"
        "-framework QuartzCore"
        "-framework Metal"
    )
endif()

# The renderer loads its shaders from a Shaders folder next to the binary
add_custom_command(TARGET StandaloneApp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
    ${D3dLib_DIR}/Shaders
    $<TARGET_FILE_DIR:StandaloneApp>/Shaders
)
