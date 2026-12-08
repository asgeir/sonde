# The tour's application (design 0064): one window with something for each of Sonde's
# tools, which an agent shows its user by following TOUR.md.
qt_add_executable(sonde-tour main.cpp)
qt_add_qml_module(sonde-tour
    URI SondeTour
    VERSION 1.0
    QML_FILES Panel.qml
    RESOURCE_PREFIX /qt/qml # where main.cpp loads it from, whatever QTP0001 says
)
target_link_libraries(sonde-tour PRIVATE Sonde::Widgets Sonde::Quick Qt6::QuickWidgets)
# Chapter 6 shows the file and line of each log message: Qt drops them where QT_NO_DEBUG is
# defined, which its CMake package does for every configuration but Debug, none included.
target_compile_definitions(sonde-tour PRIVATE QT_MESSAGELOGCONTEXT)
set_target_properties(sonde-tour PROPERTIES MACOSX_BUNDLE OFF)
