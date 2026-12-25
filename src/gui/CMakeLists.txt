qt_add_library(SondeGui ${SONDE_LIBRARY_TYPE}
    sonde/guiintegration.h
    sonde/guitools.h
    sonde/bugrecorder.h
    sonde/itemviews.h
    bugrecorder.cpp
    guiintegration_p.h
    guiintegration.cpp
    windowtools.cpp
    overflowtools_p.h
    overflowtools.cpp
    inputtools_p.h
    inputtools.cpp
    dragguard_p.h
    dragguard.cpp
    clickpoint_p.h
    clickpoint.cpp
    showntext_p.h
    showntext.cpp
    recorder.cpp
    handover_p.h
    handover.cpp
    focuseventsource_p.h
    focuseventsource.cpp
    windoweventsource_p.h
    windoweventsource.cpp
    keyboardtools.cpp
    shortcutmatch.cpp
    actiontools.cpp
    modeltools.cpp
    itemviews_p.h
    itemviews.cpp
)
add_library(Sonde::Gui ALIAS SondeGui)

generate_export_header(SondeGui
    BASE_NAME SONDE_GUI
    EXPORT_FILE_NAME ${CMAKE_CURRENT_BINARY_DIR}/sonde/sonde_gui_export.h)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(SondeGui PUBLIC SONDE_GUI_STATIC_DEFINE)
endif()

target_include_directories(SondeGui PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

target_link_libraries(SondeGui PUBLIC Sonde::Core Qt6::Gui)
# For app_info's sondeVersion.
target_compile_definitions(SondeGui PRIVATE SONDE_VERSION_STRING="${PROJECT_VERSION}")
