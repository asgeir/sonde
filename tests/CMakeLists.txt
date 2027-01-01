include(FetchContent)

# Use an installed GoogleTest if there is one, otherwise fetch a pinned release.
FetchContent_Declare(googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG        v1.17.0
    GIT_SHALLOW    TRUE
    FIND_PACKAGE_ARGS NAMES GTest CONFIG)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)
include(GoogleTest)

add_library(sonde_test_support STATIC
    support/testsupport.h
    support/testsupport.cpp
    support/testobject.h
    support/workerobject.h
    support/jsonschema.h
)
target_include_directories(sonde_test_support PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/support)
find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
target_link_libraries(sonde_test_support PUBLIC Sonde::Core Qt6::Test GTest::gtest)

# Seconds each test may take. Raised for slow builds, such as the ThreadSanitizer run
# (design 0032); a test that needs more than this anywhere else has a bug.
set(SONDE_TEST_TIMEOUT 60 CACHE STRING "Seconds each unit test may take")

# Adds a GoogleTest executable that runs with the offscreen QPA platform.
function(sonde_add_test name)
    qt_add_executable(${name} ${ARGN})
    set_target_properties(${name} PROPERTIES MACOSX_BUNDLE OFF WIN32_EXECUTABLE OFF)
    target_link_libraries(${name} PRIVATE sonde_test_support)
    # NO_PRETTY_VALUES: the names gtest gives, on every CMake. Without it CMake 3.31 keeps
    # gtest's "# GetParam() = ..." in the name of a test with a name generator, and that
    # prints CrashOrder's const char * parameters as addresses, different in each run.
    gtest_discover_tests(${name}
        NO_PRETTY_VALUES
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT ${SONDE_TEST_TIMEOUT}
        DISCOVERY_TIMEOUT 60)
    # Every test again with the transports on a worker thread (design 0015):
    # SONDE_THREADED makes each Server start in WorkerThread mode. No property value here
    # may be a list: CMake 4.3's GoogleTest module splits "A=1;B=1" into two arguments of
    # set_tests_properties, which loses B and the properties after it.
    # Tests.WorkerCopies checks that every .worker test has it.
    gtest_discover_tests(${name}
        TEST_SUFFIX ".worker"
        NO_PRETTY_VALUES
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                   ENVIRONMENT_MODIFICATION "SONDE_THREADED=set:1"
                   TIMEOUT ${SONDE_TEST_TIMEOUT}
        DISCOVERY_TIMEOUT 60)
    set_property(GLOBAL APPEND PROPERTY SONDE_TEST_BINARIES $<TARGET_FILE:${name}>)
endfunction()

sonde_add_test(sonde_core_tests
    core/main.cpp
    core/test_types.cpp
    core/test_expected.cpp
    core/test_profiles.cpp
    core/test_sessions.cpp
    core/test_modern.cpp
    core/test_modernhttp.cpp
    core/test_eventsextension.cpp
    core/test_server.cpp
    core/test_toolcall.cpp
    core/test_http.cpp
    core/test_local.cpp
    core/test_events.cpp
    core/test_eventschemas.cpp
    core/test_objecttree.cpp
    core/test_introspection.cpp
    core/test_httpparser.cpp
    core/test_limits.cpp
    core/test_protocollimits.cpp
    core/test_connections.cpp
    core/test_signals.cpp
    core/test_slots.cpp
    core/test_state.cpp
    core/test_stalls.cpp
    core/test_stacksamples.cpp
    core/test_elfsymbols.cpp
    core/test_threading.cpp
    core/test_trust.cpp
    core/test_workerobjects.cpp
    core/test_threadports.cpp
    core/test_marks.cpp
    core/test_freeze.cpp
)
target_include_directories(sonde_core_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
# Sonde's copy of Qt's signal-spy callback set, checked against Qt's private header where
# it is installed (design 0086).
# Debian and Ubuntu ship the target with qt6-base-dev and the headers in
# qt6-base-private-dev, so look for the header itself: in the include directory, or in
# QtCore's framework on macOS. (The target's own directories are generator expressions,
# and a test compile with it fails the whole configure step where they don't exist.)
find_package(Qt6 6.8 QUIET COMPONENTS CorePrivate)
set(_sonde_qobject_p FALSE)
if(TARGET Qt6::CorePrivate)
    foreach(_sonde_dir
            "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_HEADERS}/QtCore/${Qt6Core_VERSION}"
            "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_LIBS}/QtCore.framework/Headers/${Qt6Core_VERSION}")
        if(EXISTS "${_sonde_dir}/QtCore/private/qobject_p.h")
            set(_sonde_qobject_p TRUE)
        endif()
    endforeach()
endif()
if(_sonde_qobject_p)
    target_sources(sonde_core_tests PRIVATE core/test_signalspylayout.cpp
                                            core/test_connectionslayout.cpp)
    target_link_libraries(sonde_core_tests PRIVATE Qt6::CorePrivate)
else()
    message(STATUS "Qt's private headers aren't installed: the signal-spy layout test is left out")
endif()

# The sonde command's parts that need no processes (design 0030).
if(TARGET sonde_cli)
    sonde_add_test(sonde_cli_tests
        core/main.cpp
        cli/test_cli.cpp
        cli/test_relay.cpp
    )
    target_link_libraries(sonde_cli_tests PRIVATE sonde_cli)
    target_include_directories(sonde_cli_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
endif()

# <sonde/grpc.h> (design 0068): a thread port woken through a gRPC completion queue.
if(SONDE_BUILD_GRPC_EXAMPLE)
    sonde_add_test(sonde_grpc_tests
        core/main.cpp
        grpc/test_grpcport.cpp
    )
    target_link_libraries(sonde_grpc_tests PRIVATE gRPC::grpc++)
    target_include_directories(sonde_grpc_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
endif()

# Sonde::Embedded (design 0068): a process whose main() has no Qt. Each test runs in a
# process of its own, since each needs Qt untouched when it starts.
if(TARGET SondeEmbedded AND TARGET sonde-cli)
    add_executable(sonde_embedded_tests embedded/test_embedded.cpp)
    # Qt only to make a QCoreApplication for the refusals; Sonde::Core is inside Embedded.
    target_link_libraries(sonde_embedded_tests PRIVATE Sonde::Embedded Qt6::Core GTest::gtest_main)
    target_compile_definitions(sonde_embedded_tests PRIVATE SONDE_CLI="$<TARGET_FILE:sonde-cli>")
    set_target_properties(sonde_embedded_tests PROPERTIES AUTOMOC OFF)
    gtest_discover_tests(sonde_embedded_tests
        PROPERTIES TIMEOUT ${SONDE_TEST_TIMEOUT} DISCOVERY_TIMEOUT 60)
    add_dependencies(sonde_embedded_tests sonde-cli)
endif()

# Every public header, compiled the way a strict application compiles it: without Qt's
# implicit string conversions, and with everything deprecated removed (design 0031). It only
# has to build; the test runs it so a broken build shows up in ctest too.
set(_sonde_public_headers)
foreach(module Core Gui Quick Widgets Embedded)
    if(TARGET Sonde${module})
        string(TOLOWER ${module} dir)
        file(GLOB _headers RELATIVE ${PROJECT_SOURCE_DIR}/src/${dir}/sonde
             ${PROJECT_SOURCE_DIR}/src/${dir}/sonde/*.h)
        if(NOT SONDE_BUILD_GRPC_EXAMPLE)
            list(REMOVE_ITEM _headers grpc.h) # it includes gRPC's headers
        endif()
        list(APPEND _sonde_public_headers ${_headers})
    endif()
endforeach()
list(TRANSFORM _sonde_public_headers REPLACE "(.+)" "#include <sonde/\\1>")
list(JOIN _sonde_public_headers "\n" _sonde_includes)
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/headers/allheaders.cpp CONTENT
     "// Generated by tests/CMakeLists.txt: every public header.\n${_sonde_includes}\n\nint main()\n{\n    return 0;\n}\n")
# The server MCP's conformance suite runs against (design 0089), on the public API only;
# tests/conformance/run.py runs the suite.
# A server that is a child of the application, with a worker thread, lets it exit.
qt_add_executable(sonde_exit_owned_server core/exit_owned_server.cpp)
set_target_properties(sonde_exit_owned_server PROPERTIES MACOSX_BUNDLE OFF WIN32_EXECUTABLE OFF)
target_link_libraries(sonde_exit_owned_server PRIVATE Sonde::Core)
add_test(NAME ServerOwnedByTheApplication.ExitsWithAWorkerThread COMMAND sonde_exit_owned_server)
set_tests_properties(ServerOwnedByTheApplication.ExitsWithAWorkerThread PROPERTIES TIMEOUT 30)

# A program that listens and then crashes, for the crash record's tests (design 0139).
qt_add_executable(sonde_crash_child core/crash_child.cpp)
set_target_properties(sonde_crash_child PROPERTIES MACOSX_BUNDLE OFF WIN32_EXECUTABLE OFF)
target_link_libraries(sonde_crash_child PRIVATE Sonde::Core)
add_dependencies(sonde_core_tests sonde_crash_child)
target_compile_definitions(sonde_core_tests PRIVATE
    SONDE_CRASH_CHILD="$<TARGET_FILE:sonde_crash_child>")

# Whether the event-notify callback is registered as the library loads (design 0120): with
# SONDE_LOCAL set, and without either variable that makes a server listen.
qt_add_executable(sonde_early_callback core/early_callback.cpp)
set_target_properties(sonde_early_callback PROPERTIES MACOSX_BUNDLE OFF WIN32_EXECUTABLE OFF)
target_include_directories(sonde_early_callback PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(sonde_early_callback PRIVATE Sonde::Core)
add_test(NAME EventCallback.RegisteredAtLoadWhenTheServerWillListen
         COMMAND sonde_early_callback early)
set_tests_properties(EventCallback.RegisteredAtLoadWhenTheServerWillListen PROPERTIES
    TIMEOUT 30 ENVIRONMENT_MODIFICATION "SONDE_LOCAL=set:sonde-early-callback;SONDE_HTTP=unset:")
add_test(NAME EventCallback.RegisteredAtInstallOtherwise COMMAND sonde_early_callback late)
set_tests_properties(EventCallback.RegisteredAtInstallOtherwise PROPERTIES
    TIMEOUT 30 ENVIRONMENT_MODIFICATION "SONDE_LOCAL=unset:;SONDE_HTTP=unset:")

qt_add_executable(sonde-conformance-fixture conformance/fixture.cpp)
set_target_properties(sonde-conformance-fixture PROPERTIES MACOSX_BUNDLE OFF WIN32_EXECUTABLE OFF)
target_link_libraries(sonde-conformance-fixture PRIVATE Sonde::Core)

qt_add_executable(sonde_header_check ${CMAKE_CURRENT_BINARY_DIR}/headers/allheaders.cpp)
set_target_properties(sonde_header_check PROPERTIES MACOSX_BUNDLE OFF WIN32_EXECUTABLE OFF)
target_link_libraries(sonde_header_check PRIVATE Sonde::Core)
if(SONDE_BUILD_GRPC_EXAMPLE)
    target_link_libraries(sonde_header_check PRIVATE gRPC::grpc++)
endif()
if(TARGET SondeEmbedded)
    # Its headers only: its library holds a second Sonde::Core when that is static.
    target_include_directories(sonde_header_check PRIVATE
        $<TARGET_PROPERTY:SondeEmbedded,INTERFACE_INCLUDE_DIRECTORIES>)
endif()
foreach(module Gui Widgets Quick)
    if(TARGET Sonde${module})
        target_link_libraries(sonde_header_check PRIVATE Sonde::${module})
    endif()
endforeach()
target_compile_definitions(sonde_header_check PRIVATE
    QT_NO_CAST_FROM_ASCII QT_NO_CAST_TO_ASCII QT_NO_CAST_FROM_BYTEARRAY
    QT_NO_URL_CAST_FROM_STRING QT_NO_NARROWING_CONVERSIONS_IN_CONNECT
    "SONDE_DISABLE_DEPRECATED_BEFORE=0x7fffffff")
add_test(NAME sonde_header_check COMMAND sonde_header_check)

# The notebook example's automation interface (examples/notebook/, design 0033).
if(TARGET notebook-core)
    sonde_add_test(sonde_notebook_tests
        core/main.cpp
        notebook/test_notebook.cpp
    )
    target_link_libraries(sonde_notebook_tests PRIVATE notebook-core)
endif()

# The stream-player example's pipeline (examples/stream-player/, design 0057).
if(TARGET stream-player-core)
    sonde_add_test(sonde_stream_player_tests
        stream-player/main.cpp
        stream-player/test_pipeline.cpp
    )
    target_link_libraries(sonde_stream_player_tests PRIVATE stream-player-core)
endif()

if(TARGET SondeWidgets AND TARGET SondeQuick)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Qml)
    sonde_add_test(sonde_gui_tests
        gui/main.cpp
        gui/guifixture.h
        gui/test_windows.cpp
        gui/test_input.cpp
        gui/test_dragwait.cpp
        gui/test_inputchanges.cpp
        gui/test_stillwait.cpp
        gui/test_inputlogged.cpp
        gui/test_inputstalls.cpp
        gui/test_handover.cpp
        gui/test_signaltrace.cpp
        gui/test_eventschemas.cpp
        gui/test_statediff_popups.cpp
        gui/test_graphicsview.cpp
        gui/test_focushover.cpp
        gui/test_bugrecorder.cpp
        gui/test_trace.cpp
        gui/test_recording.cpp
        gui/test_widgets.cpp
        gui/test_quick.cpp
        gui/test_qmlwindows.cpp
        gui/test_actions.cpp
        gui/test_shortcutmatch.cpp
        gui/test_models.cpp
        gui/test_itemviews.cpp
        gui/test_layout.cpp
        gui/test_overflow.cpp
        gui/test_bindings.cpp
        gui/test_qmltemplates.cpp
        gui/test_instruments.cpp
        gui/test_catalogue.cpp
        gui/test_jitstacks.cpp
        gui/test_eventstacks.cpp
        gui/test_visibility.cpp
    )
    target_link_libraries(sonde_gui_tests PRIVATE Sonde::Widgets Sonde::Quick Qt6::Qml)
    # A program that crashes in C++ called from JavaScript (design 0147).
    qt_add_executable(sonde_jit_crash_child gui/jit_crash_child.cpp)
    set_target_properties(sonde_jit_crash_child PROPERTIES MACOSX_BUNDLE OFF WIN32_EXECUTABLE OFF)
    target_link_libraries(sonde_jit_crash_child PRIVATE Sonde::Core Qt6::Qml)
    add_dependencies(sonde_gui_tests sonde_jit_crash_child)
    target_compile_definitions(sonde_gui_tests PRIVATE
        SONDE_JIT_CRASH_CHILD="$<TARGET_FILE:sonde_jit_crash_child>")
    # A template library compiled into the tests, for addTemplateLibrary() (design 0034).
    qt_add_resources(sonde_gui_tests sonde_test_templates
        PREFIX /testlib
        BASE gui/testlib
        FILES
            gui/testlib/hello.qml
            gui/testlib/components/Greeting.qml
            gui/testlib/components/values/QColor.qml)
    target_include_directories(sonde_gui_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/quick
                                                       ${PROJECT_SOURCE_DIR}/src/gui
                                                       ${PROJECT_SOURCE_DIR}/src/core)
    # QML in a QQuickWidget (design 0065), where Qt Quick Widgets is installed.
    find_package(Qt6 6.8 QUIET COMPONENTS QuickWidgets)
    if(Qt6QuickWidgets_FOUND)
        target_sources(sonde_gui_tests PRIVATE gui/test_quickwidget.cpp)
        target_link_libraries(sonde_gui_tests PRIVATE Qt6::QuickWidgets)
    endif()
    # sonde-viewer's extension (design 0071), where it is built.
    if(TARGET sonde_viewer_core)
        target_sources(sonde_gui_tests PRIVATE gui/test_viewer.cpp)
        target_link_libraries(sonde_gui_tests PRIVATE sonde_viewer_core)
    endif()
    # test_inputlogged.cpp looks for the file a message was logged in, which Qt leaves out of an
    # optimised build otherwise.
    target_compile_definitions(sonde_gui_tests PRIVATE QT_MESSAGELOGCONTEXT)
    # The docs whose tool tables test_catalogue.cpp compares with tools/list.
    target_compile_definitions(sonde_gui_tests PRIVATE SONDE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
    # A drag the application starts, on the minimal platform: offscreen's drag is a stub that
    # ends at once; minimal has Qt's own, QSimpleDrag, a loop driven by Qt's input as xcb's is.
    add_test(NAME GuiTest.ADragTheApplicationStartsIsDropped.minimal
             COMMAND sonde_gui_tests --gtest_filter=GuiTest.ADragTheApplicationStartsIsDropped)
    set_tests_properties(GuiTest.ADragTheApplicationStartsIsDropped.minimal PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=minimal" TIMEOUT ${SONDE_TEST_TIMEOUT})
    add_test(NAME GuiTest.ADragSlowToStartIsStillADrag.minimal
             COMMAND sonde_gui_tests --gtest_filter=GuiTest.ADragSlowToStartIsStillADrag)
    set_tests_properties(GuiTest.ADragSlowToStartIsStillADrag.minimal PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=minimal" TIMEOUT ${SONDE_TEST_TIMEOUT})
    add_test(NAME GuiTest.ADragHoldsOverAPointAndDropsOnWhatAppeared.minimal
             COMMAND sonde_gui_tests
                     --gtest_filter=GuiTest.ADragHoldsOverAPointAndDropsOnWhatAppeared)
    set_tests_properties(GuiTest.ADragHoldsOverAPointAndDropsOnWhatAppeared.minimal PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=minimal" TIMEOUT ${SONDE_TEST_TIMEOUT})
    # The review of 1.21.0: drags whose loop ends, or whose steps run, in unusual places.
    add_test(NAME GuiTest.AHoldOutlivesTheApplicationsDrag.minimal
             COMMAND sonde_gui_tests --gtest_filter=GuiTest.AHoldOutlivesTheApplicationsDrag)
    set_tests_properties(GuiTest.AHoldOutlivesTheApplicationsDrag.minimal PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=minimal" TIMEOUT ${SONDE_TEST_TIMEOUT})
    add_test(NAME GuiTest.ALookupOutlivesTheApplicationsDrag.minimal
             COMMAND sonde_gui_tests --gtest_filter=GuiTest.ALookupOutlivesTheApplicationsDrag)
    set_tests_properties(GuiTest.ALookupOutlivesTheApplicationsDrag.minimal PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=minimal" TIMEOUT ${SONDE_TEST_TIMEOUT})
    add_test(NAME GuiTest.ACancelledDragDropsNothing.minimal
             COMMAND sonde_gui_tests --gtest_filter=GuiTest.ACancelledDragDropsNothing)
    set_tests_properties(GuiTest.ACancelledDragDropsNothing.minimal PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=minimal" TIMEOUT ${SONDE_TEST_TIMEOUT})
    # A drag into a menu it opens, and one cancelled when its point never appears (design 0144).
    add_test(NAME GuiTest.ADragFindsTheOpenMenusEntryAmongOldOnes.minimal
             COMMAND sonde_gui_tests --gtest_filter=GuiTest.ADragFindsTheOpenMenusEntryAmongOldOnes)
    set_tests_properties(GuiTest.ADragFindsTheOpenMenusEntryAmongOldOnes.minimal PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=minimal" TIMEOUT ${SONDE_TEST_TIMEOUT})
    add_test(NAME GuiTest.ADragDropsOnAnEntryOfAMenuItOpens.minimal
             COMMAND sonde_gui_tests --gtest_filter=GuiTest.ADragDropsOnAnEntryOfAMenuItOpens)
    set_tests_properties(GuiTest.ADragDropsOnAnEntryOfAMenuItOpens.minimal PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=minimal" TIMEOUT ${SONDE_TEST_TIMEOUT})
    add_test(NAME GuiTest.ADragWhosePointNeverAppearsIsCancelled.minimal
             COMMAND sonde_gui_tests --gtest_filter=GuiTest.ADragWhosePointNeverAppearsIsCancelled)
    set_tests_properties(GuiTest.ADragWhosePointNeverAppearsIsCancelled.minimal PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=minimal" TIMEOUT ${SONDE_TEST_TIMEOUT})
    # A drag from the background (design 0141): minimal shows the drag's pixmap window, and
    # focuses it, inside the call.
    add_test(NAME GuiTest.DragFromTheBackgroundActsInsideQt.minimal
             COMMAND sonde_gui_tests --gtest_filter=GuiTest.DragFromTheBackgroundActsInsideQt)
    set_tests_properties(GuiTest.DragFromTheBackgroundActsInsideQt.minimal PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=minimal" TIMEOUT ${SONDE_TEST_TIMEOUT})
    # And in a window whose transient child has the focus (design 0143).
    add_test(NAME GuiTest.DragActivatesAWindowWhoseTransientChildHasTheFocus.minimal
             COMMAND sonde_gui_tests
                     --gtest_filter=GuiTest.DragActivatesAWindowWhoseTransientChildHasTheFocus)
    set_tests_properties(GuiTest.DragActivatesAWindowWhoseTransientChildHasTheFocus.minimal
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=minimal" TIMEOUT ${SONDE_TEST_TIMEOUT})
    # Qt's real platform on Windows, where a drag waits for the mouse (design 0146). One at a
    # time, by themselves: they need the keyboard focus, which another window would take.
    if(WIN32)
        # Read from the file, so that a new test can't be left out.
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS gui/test_dragwait.cpp)
        file(STRINGS gui/test_dragwait.cpp sonde_drag_tests REGEX "^TEST_F\\(DragWait, ")
        list(TRANSFORM sonde_drag_tests REPLACE "^TEST_F\\(DragWait, ([A-Za-z0-9]+)\\).*" "\\1")
        foreach(test IN LISTS sonde_drag_tests)
            add_test(NAME DragWait.${test}.windows
                     COMMAND sonde_gui_tests --gtest_filter=DragWait.${test})
            set_tests_properties(DragWait.${test}.windows PROPERTIES
                ENVIRONMENT "QT_QPA_PLATFORM=windows" RUN_SERIAL TRUE
                TIMEOUT ${SONDE_TEST_TIMEOUT})
        endforeach()
    endif()
endif()

# The ticket-triage example (examples/ticket-triage): its ticket server, Chores' own
# tests, and that each bug planted in Chores still reproduces. No model or API key.
if(TARGET chores AND TARGET sonde-cli)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME TicketTriage.Example
        COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/examples/ticket-triage/check.py
                --sonde $<TARGET_FILE:sonde-cli> $<TARGET_FILE:chores> $<TARGET_FILE:chores-tests>)
    set_tests_properties(TicketTriage.Example PROPERTIES TIMEOUT 120)
endif()

# The report on a tour run (design 0076), on records made up in the test: the runs
# themselves need Docker and Claude Code, and are made by hand.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME TourRun.Report
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tour-run/test_report.py)

# That each unit test's .worker copy runs on a worker thread, with the plain copy's other
# properties, as ctest registered them.
add_test(NAME Tests.WorkerCopies
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/check_worker_copies.py
            ${CMAKE_CTEST_COMMAND} ${PROJECT_BINARY_DIR})

# The macos-local status (design 0157): what tools/macos_status.py posts, with `gh` stubbed,
# and the legs tools/ci_changes.py gives CI's test job.
add_test(NAME Tools.MacosLocal
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_macos_local.py)

# Sonde injected into applications that don't embed it (design 0117): a widgets and a Qt
# Quick application with no Sonde in them, driven through the injected server.
if(TARGET SondeInject AND TARGET SondeInjectWidgets AND TARGET SondeInjectQuick
   AND TARGET sonde-cli AND TARGET sonde-widgets-demo)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Qml Quick)
    qt_add_executable(sonde_plain_widgets inject/plain-widgets.cpp)
    target_link_libraries(sonde_plain_widgets PRIVATE Qt6::Widgets)
    qt_add_executable(sonde_plain_quick inject/plain-quick.cpp)
    target_link_libraries(sonde_plain_quick PRIVATE Qt6::Qml Qt6::Quick)
    set_target_properties(sonde_plain_widgets sonde_plain_quick PROPERTIES
        MACOSX_BUNDLE OFF WIN32_EXECUTABLE OFF)
    add_test(NAME Inject.PlainApplications
        COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/inject_test.py
                ${PROJECT_BINARY_DIR} $<TARGET_FILE:sonde_plain_widgets>
                $<TARGET_FILE:sonde_plain_quick> $<TARGET_FILE:sonde-widgets-demo>)
    set_tests_properties(Inject.PlainApplications PROPERTIES TIMEOUT 120)
    # The test loads them: built with the applications.
    add_dependencies(sonde_plain_widgets SondeInject SondeInjectWidgets SondeInjectQuick sonde-cli)
endif()
