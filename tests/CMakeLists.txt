# Headless unit tests for D3dLib.
#
# The suite is a single plain C++20 executable with its own minimal harness
# (TestFramework.h), so it needs no downloads beyond what D3dLib already uses.
# Nothing here creates a window, and there is no global state: every test
# builds its own queues / ViewerContext instances. The renderer tests draw
# through a mock IGpuDevice; only RenderSmokeTests.cpp touches the platform's
# real device (offscreen), and it skips itself where there is none.

set(D3dLibTests_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/TestFramework.h
    ${CMAKE_CURRENT_SOURCE_DIR}/TestMain.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/CameraTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EigenHelpersTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/MeshPrimitiveTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/MessageQueueTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/RenderSmokeTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/ReturnQueueTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/RhiTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/VecTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/VertexLayoutTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/ViewerContextTests.cpp
)

add_executable(D3dLibTests ${D3dLibTests_SOURCES})

target_include_directories(D3dLibTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

target_link_libraries(D3dLibTests PRIVATE D3dLib)

# The smoke test renders with the real shader sources
target_compile_definitions(D3dLibTests PRIVATE
    D3D_TEST_SHADER_ROOT="${D3dLib_DIR}"
)

target_compile_definitions(D3dLibTests PRIVATE
    $<$<CONFIG:Debug>:_DEBUG>
    $<$<CONFIG:Release>:NDEBUG>
)

add_test(NAME D3dLibTests COMMAND D3dLibTests)

# The threading tests are bounded internally; this only guards against a hang
set_tests_properties(D3dLibTests PROPERTIES TIMEOUT 300)
