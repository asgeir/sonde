# The player's own code, in a library of its own so that its tests can use it
# (tests/stream-player/). It needs nothing of Sonde: only main.cpp starts a server.
qt_add_library(stream-player-core STATIC
    media.h media.cpp
    stages.h stages.cpp
    network.h network.cpp
    pipeline.h pipeline.cpp
    supervisor.h supervisor.cpp
    frameview.h frameview.cpp
)
qt_add_qml_module(stream-player-core
    URI StreamPlayer
    VERSION 1.0
    QML_FILES Main.qml
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/StreamPlayer
)
target_include_directories(stream-player-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(stream-player-core PUBLIC Qt6::Gui Qt6::Qml Qt6::Quick)

qt_add_executable(stream-player main.cpp)
target_link_libraries(stream-player PRIVATE stream-player-core stream-player-coreplugin Sonde::Quick)
set_target_properties(stream-player PROPERTIES MACOSX_BUNDLE OFF)
