# sonde-viewer: `sonde view`, a bridge that can draw (design 0071). A Qt Quick program with
# Sonde::Quick inside, which relays as `sonde bridge` does and adds the window tools a process
# without windows lacks. Its own code is in a library, so the tests can link it too.
add_library(sonde_viewer_core STATIC
    daemonclient.h
    daemonclient.cpp
    mirrors.h
    mirrors.cpp
    remotemodel.h
    remotemodel.cpp
    viewer.h
    viewer.cpp)
target_include_directories(sonde_viewer_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(sonde_viewer_core PUBLIC
    sonde_bridge_core Sonde::Core Sonde::Gui Sonde::Quick Qt6::Gui Qt6::Qml Qt6::Quick)
target_compile_definitions(sonde_viewer_core PUBLIC SONDE_VIEWER_VERSION="${PROJECT_VERSION}")
set_target_properties(sonde_viewer_core PROPERTIES AUTOMOC ON)

qt_add_executable(sonde-viewer main.cpp)
target_link_libraries(sonde-viewer PRIVATE sonde_viewer_core sonde_cli)
target_compile_definitions(sonde-viewer PRIVATE SONDE_VERSION_STRING="${PROJECT_VERSION}")
# Beside sonde, where `sonde view` looks for it first.
set_target_properties(sonde-viewer PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    MACOSX_BUNDLE OFF
    WIN32_EXECUTABLE OFF)
