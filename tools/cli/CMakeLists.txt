# The sonde command (design 0030): QtCore and QtNetwork, and Sonde::Core's private code, so
# that it computes instance keys, paths and the trust store as the application does.

# Everything but main(), so the unit tests can link it too.
add_library(sonde_cli STATIC
    arguments.h
    arguments.cpp
    bridgecommand.h
    bridgecommand.cpp
    client.h
    client.cpp
    stream.h
    stream.cpp
    common.h
    common.cpp
    describe.h
    describe.cpp
    endpoints.h
    endpoints.cpp
    commands.h
    commands.cpp
    completion.h
    completion.cpp
    manpage.h
    manpage.cpp
    http.h
    http.cpp
    migrate.h
    migrate.cpp
    processes.h
    processinfo.cpp
    processstart.cpp
    processstop.cpp
    project.h
    project.cpp
    resources.h
    resources.cpp
    replaceprocess.h
    replaceprocess.cpp
    run.h
    run.cpp
    marks.h
    marks.cpp
    symbolize.h
    symbolize.cpp
    trustcommand.h
    trustcommand.cpp
    record.h
    record.cpp
    relay.h
    relay.cpp
    types.h
    types.cpp
)
target_include_directories(sonde_cli
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
    PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(sonde_cli PUBLIC Qt6::Core Qt6::Network Sonde::Core sonde_bridge_core)
target_compile_definitions(sonde_cli PRIVATE SONDE_VERSION_STRING="${PROJECT_VERSION}")
# Where an installed sonde finds libsonde-inject (design 0117), from its own directory.
file(RELATIVE_PATH sonde_relative_libdir "/prefix/${CMAKE_INSTALL_BINDIR}"
     "/prefix/${CMAKE_INSTALL_LIBDIR}")
target_compile_definitions(sonde_cli PRIVATE SONDE_RELATIVE_LIBDIR="${sonde_relative_libdir}")
# The command ends with an exception (Exit, in common.h) that main() catches, so it is built
# with exceptions even in an application built without them (-fno-exceptions, or MSVC without
# /EHsc). PUBLIC: its program and its tests catch Exit too. RTTI it doesn't need.
target_compile_options(sonde_cli PUBLIC
    $<IF:$<STREQUAL:${CMAKE_CXX_COMPILER_FRONTEND_VARIANT},MSVC>,/EHsc,-fexceptions>)

# `sonde run`: repro scripts in QuickJS (design 0035).
if(SONDE_BUILD_SCRIPTING)
    include(${PROJECT_SOURCE_DIR}/cmake/SondeQuickJS.cmake)
    target_sources(sonde_cli PRIVATE script.h script.cpp)
    target_link_libraries(sonde_cli PRIVATE qjs)
    target_compile_definitions(sonde_cli PUBLIC SONDE_SCRIPTING=1)
endif()

# Named sonde-cli, so it can't clash with an application's own sonde target; the program is
# sonde, at the top of the build directory, where templates find it (design 0030).
# `add_subdirectory(sonde)` gives Sonde's own build that path, so say how to avoid it here:
# otherwise the link fails, saying only that the program's path is a directory.
if(PROJECT_BINARY_DIR STREQUAL "${CMAKE_BINARY_DIR}/sonde")
    message(FATAL_ERROR
        "Sonde's build directory is ${PROJECT_BINARY_DIR}, where the sonde program goes. "
        "Give it another one, as in add_subdirectory(sonde sonde-build), or keep Sonde in "
        "another folder, such as third_party/sonde.")
endif()
qt_add_executable(sonde-cli main.cpp)
target_link_libraries(sonde-cli PRIVATE sonde_cli)
target_compile_definitions(sonde-cli PRIVATE SONDE_VERSION_STRING="${PROJECT_VERSION}")
set_target_properties(sonde-cli PROPERTIES
    OUTPUT_NAME sonde
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    MACOSX_BUNDLE OFF
    WIN32_EXECUTABLE OFF)
# Scripts run on the main thread, and QuickJS lets a script's recursion use 1 MB of it before
# throwing RangeError. Windows gives a main thread 1 MB, so the program crashed first; 8 MB,
# as QuickJS's own programs are linked with (design 0115). Elsewhere the main thread has 8 MB.
if(WIN32 AND SONDE_BUILD_SCRIPTING)
    if(MSVC)
        target_link_options(sonde-cli PRIVATE /STACK:8388608)
    elseif(MINGW)
        target_link_options(sonde-cli PRIVATE -Wl,--stack,8388608)
    endif()
endif()

# Its man pages and shell completions (design 0036), written by the sonde just built, into
# share/ in the build directory: `man -l build/share/man/man1/sonde.1` works without
# installing. Not on Windows, and not when cross-compiling, where the built sonde can't run.
if(NOT WIN32)
    if(CMAKE_CROSSCOMPILING)
        message(STATUS "Cross-compiling: sonde's man pages and shell completions aren't made")
    else()
        set(_share ${PROJECT_BINARY_DIR}/share)
        set(_files)
        foreach(spec
                "man/man1/sonde.1|__man|sonde"
                "man/man1/sonde-bridge.1|__man|sonde-bridge"
                "man/man1/sonde-viewer.1|__man|sonde-viewer"
                "bash-completion/completions/sonde|completion|bash"
                "bash-completion/completions/sonde-bridge|completion|bash"
                "zsh/site-functions/_sonde|completion|zsh")
            string(REPLACE "|" ";" parts "${spec}")
            list(GET parts 0 file)
            list(GET parts 1 command)
            list(GET parts 2 argument)
            get_filename_component(dir ${_share}/${file} DIRECTORY)
            add_custom_command(OUTPUT ${_share}/${file}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${dir}
                COMMAND ${CMAKE_COMMAND} -DSONDE=$<TARGET_FILE:sonde-cli> -DCOMMAND=${command}
                        -DARGUMENT=${argument} -DOUT=${_share}/${file}
                        -P ${PROJECT_SOURCE_DIR}/cmake/SondeShellFiles.cmake
                DEPENDS sonde-cli ${PROJECT_SOURCE_DIR}/cmake/SondeShellFiles.cmake
                COMMENT "Writing ${file}"
                VERBATIM)
            list(APPEND _files ${_share}/${file})
        endforeach()
        add_custom_target(sonde_shell_files ALL DEPENDS ${_files})
    endif()
endif()
