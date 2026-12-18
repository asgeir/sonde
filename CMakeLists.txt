cmake_minimum_required(VERSION 3.24)

project(Sonde
    VERSION 1.19.1
    DESCRIPTION "Embeddable Model Context Protocol server for Qt applications"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(SONDE_BUILD_GUI      "Build the Sonde::Gui window/input/screenshot tools" ON)
option(SONDE_BUILD_WIDGETS  "Build the Sonde::Widgets integration (if Qt6::Widgets is available)" ON)
option(SONDE_BUILD_QUICK    "Build the Sonde::Quick integration (if Qt6::Quick is available)" ON)
option(SONDE_BUILD_BRIDGE   "Build sonde-bridge (stdio <-> QLocalSocket)" ON)
option(SONDE_BUILD_CLI      "Build the sonde command (at the top of the build directory)" ON)
option(SONDE_BUILD_VIEWER   "Build sonde-viewer, which `sonde view` runs (design 0071; needs the sonde command and Sonde::Quick)" ON)
option(SONDE_BUILD_INJECT   "Build libsonde-inject, for an application that doesn't embed Sonde (design 0117; Linux and macOS, static builds)" ON)
option(SONDE_BUILD_EMBEDDED "Build Sonde::Embedded, for code that isn't Qt (design 0068; on Windows only with BUILD_SHARED_LIBS)" ON)
option(SONDE_BUILD_EXAMPLES "Build the example applications" ${PROJECT_IS_TOP_LEVEL})
option(SONDE_BUILD_GRPC_EXAMPLE "Build the gRPC example and the tests of <sonde/grpc.h> (design 0068; needs gRPC)" OFF)
option(SONDE_BUILD_TESTS    "Build the GoogleTest unit tests" ${PROJECT_IS_TOP_LEVEL})
option(SONDE_COVERAGE       "Instrument for source-based code coverage (Clang) and add a 'coverage' target" OFF)
option(SONDE_BUILD_CHAOS    "Build the chaos test (design 0029; it runs only in its container, tests/chaos/run.py)" OFF)
option(SONDE_BUILD_FUZZERS  "Build libFuzzer targets (Clang with libFuzzer; see tests/fuzz)" OFF)
option(SONDE_BUILD_SCRIPTING "Build `sonde run`, which runs JavaScript repro scripts in QuickJS (fetched if not installed)" ON)
option(SONDE_INSTALL_SHELL_FILES "Install sonde's man pages and bash and zsh completions (not on Windows)" ON)
option(SONDE_CLANG_TIDY_CACHE "Skip clang-tidy for files whose last check was clean and whose input is unchanged" ON)
option(SONDE_STRICT_WARNINGS "Build Sonde's own targets with strict warnings, as errors" ${PROJECT_IS_TOP_LEVEL})
option(SONDE_INSTALL        "Add install rules and the CMake package (off when Sonde is part of another build)" ${PROJECT_IS_TOP_LEVEL})

# Static by default so the server can be dropped into an application without
# shipping extra libraries; set BUILD_SHARED_LIBS=ON for shared libraries.
if(BUILD_SHARED_LIBS)
    set(SONDE_LIBRARY_TYPE SHARED)
else()
    set(SONDE_LIBRARY_TYPE STATIC)
endif()

# Part of another build, Sonde finds packages in its own directory scope, where the
# application's can't see their targets: Qt's finalizer, walking the application's
# dependencies, then warns that Qt6::Network doesn't exist, and with a static Qt it can't
# import that module's plugins. Global, they are visible to the application too.
if(NOT PROJECT_IS_TOP_LEVEL)
    set(CMAKE_FIND_PACKAGE_TARGETS_GLOBAL ON)
endif()

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Network)
if(SONDE_BUILD_GRPC_EXAMPLE)
    # Only for the example and the tests: <sonde/grpc.h> is header-only, and no Sonde
    # library links gRPC.
    # Debian's and Ubuntu's gRPC package links protobuf::libprotobuf without finding it.
    find_package(Protobuf REQUIRED)
    find_package(gRPC CONFIG REQUIRED)
endif()
qt_standard_project_setup()

include(GenerateExportHeader)
include(GNUInstallDirs)
list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(SondeTooling)
include(SondeWarnings)

add_subdirectory(src/core)
if(SONDE_BUILD_EMBEDDED)
    if(WIN32 AND NOT BUILD_SHARED_LIBS)
        # A DLL exports only what is marked for it, and a static Sonde::Core marks nothing.
        message(STATUS "Sonde::Embedded needs BUILD_SHARED_LIBS=ON on Windows; not built")
    else()
        add_subdirectory(src/embedded)
    endif()
endif()

if(SONDE_BUILD_GUI)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Gui)
    add_subdirectory(src/gui)

    if(SONDE_BUILD_WIDGETS)
        find_package(Qt6 6.8 QUIET COMPONENTS Widgets)
        if(Qt6Widgets_FOUND)
            add_subdirectory(src/widgets)
        endif()
    endif()

    if(SONDE_BUILD_QUICK)
        find_package(Qt6 6.8 QUIET COMPONENTS Quick)
        if(Qt6Quick_FOUND)
            add_subdirectory(src/quick)
        endif()
    endif()

    # Needs the loader's variables, which Windows hasn't (design 0117), and a static Sonde
    # to hold: linked to a shared libSondeCore, it takes that for the application's own
    # Sonde and steps aside (0117's implementation notes).
    if(SONDE_BUILD_INJECT AND UNIX AND NOT BUILD_SHARED_LIBS)
        add_subdirectory(src/inject)
    elseif(SONDE_BUILD_INJECT AND UNIX)
        message(STATUS "libsonde-inject: not built, since it needs a static Sonde "
                       "(BUILD_SHARED_LIBS is ON)")
    endif()
endif()

if(SONDE_BUILD_BRIDGE OR SONDE_BUILD_CLI)
    add_subdirectory(tools/bridge) # the bridge, which the sonde command runs too
endif()

if(SONDE_BUILD_CLI)
    add_subdirectory(tools/cli)
endif()

if(SONDE_BUILD_VIEWER AND SONDE_BUILD_CLI AND TARGET SondeQuick)
    add_subdirectory(tools/viewer)
endif()

if(SONDE_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(SONDE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(SONDE_BUILD_FUZZERS)
    add_subdirectory(tests/fuzz)
endif()

if(SONDE_BUILD_CHAOS AND TARGET SondeWidgets AND TARGET SondeQuick)
    add_subdirectory(tests/chaos)
endif()

# Sonde's own docs, clang-tidy and coverage targets: not in an application's build, where
# their global names (docs, clang-tidy) would clash with its own.
if(PROJECT_IS_TOP_LEVEL)
    sonde_add_tooling_targets()
endif()
sonde_apply_warnings()

include(SondeInstall)
sonde_set_library_properties()
if(SONDE_INSTALL)
    sonde_install()
endif()
