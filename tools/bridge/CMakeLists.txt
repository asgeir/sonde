# The bridge between stdio and a local socket, which sonde-bridge and `sonde bridge` both run
# (design 0030). QtCore and QtNetwork only: sonde-bridge runs in containers. Added for either.
add_library(sonde_bridge_core STATIC bridge.h bridge.cpp upstream.h)
target_include_directories(sonde_bridge_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# localname_p.h, header-only and QtCore only: who holds a socket name (design 0105). Public:
# upstream.h includes it, and the viewer includes upstream.h.
target_include_directories(sonde_bridge_core PUBLIC ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(sonde_bridge_core PUBLIC Qt6::Core Qt6::Network)
# The version the bridge gives when it answers initialize itself (design 0038).
target_compile_definitions(sonde_bridge_core PRIVATE SONDE_BRIDGE_VERSION="${PROJECT_VERSION}")

if(SONDE_BUILD_BRIDGE)
    qt_add_executable(sonde-bridge main.cpp)
    target_link_libraries(sonde-bridge PRIVATE sonde_bridge_core)
    set_target_properties(sonde-bridge PROPERTIES MACOSX_BUNDLE OFF WIN32_EXECUTABLE OFF)
endif()
