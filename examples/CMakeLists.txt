# Each example builds into its own directory, build/examples/<name>/, on every platform, as the
# docs and the examples' .sonde/config.json expect. qt_standard_project_setup() puts every Windows
# executable at the top of the build directory instead, beside the DLLs; that is kept only when
# Sonde itself is built shared, so the examples find its DLLs.
if(WIN32 AND NOT BUILD_SHARED_LIBS)
    unset(CMAKE_RUNTIME_OUTPUT_DIRECTORY)
endif()

# A server in plain C++ with Sonde::Embedded, and its Qt client (design 0068).
if(TARGET SondeEmbedded)
    add_subdirectory(plain-server)
    # The same server on gRPC, its loop's port woken through the completion queue.
    if(SONDE_BUILD_GRPC_EXAMPLE)
        add_subdirectory(grpc-server)
    endif()
endif()

# A release-build automation interface: Sonde::Core and Qt Widgets only.
find_package(Qt6 6.8 QUIET COMPONENTS Widgets)
if(Qt6Widgets_FOUND)
    add_subdirectory(notebook)
endif()
if(TARGET SondeWidgets)
    add_subdirectory(widgets)
    add_subdirectory(acme-orders)
    add_subdirectory(graphics-scene)
    # Chores has bugs planted on purpose, for the ticket-triage example's agent to find.
    add_subdirectory(ticket-triage/app)
endif()
if(TARGET SondeQuick)
    find_package(Qt6 6.8 QUIET COMPONENTS Qml)
    if(Qt6Qml_FOUND)
        add_subdirectory(quick)
        add_subdirectory(stream-player) # a pipeline on worker threads (design 0057)
    endif()
    if(TARGET SondeWidgets)
        add_subdirectory(pump-monitor) # uses ui_open, so it needs both
        add_subdirectory(parts-bin) # the same
        find_package(Qt6 6.8 QUIET COMPONENTS QuickWidgets)
        if(Qt6QuickWidgets_FOUND)
            add_subdirectory(tour) # the guided tour (design 0064)
        endif()
    endif()
endif()
