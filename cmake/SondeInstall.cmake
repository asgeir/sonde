# Installing Sonde, and the CMake package find_package(Sonde) uses (design 0025).

include(CMakePackageConfigHelpers)

set(SONDE_PACKAGE_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/Sonde")

# The libraries that were built, as component name and target.
function(_sonde_libraries out_components)
    set(components)
    foreach(component Core Gui Widgets Quick Embedded)
        if(TARGET Sonde${component})
            list(APPEND components ${component})
        endif()
    endforeach()
    set(${out_components} ${components} PARENT_SCOPE)
endfunction()

# Properties every library gets, installed or not: its exported name (Sonde::Core, ...),
# its version, Qt's Debug postfix on Windows, and an RPATH to find the other libraries.
function(sonde_set_library_properties)
    _sonde_libraries(components)
    if(APPLE)
        set(rpath "@loader_path")
    else()
        set(rpath "$ORIGIN")
    endif()
    foreach(component IN LISTS components)
        set_target_properties(Sonde${component} PROPERTIES
            EXPORT_NAME ${component}
            VERSION ${PROJECT_VERSION}
            # The ABI stays the same only within a minor version (design 0031).
            SOVERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
            INSTALL_RPATH "${rpath}"
            # And Qt's library directory, as it was linked: CMake drops the build RPATH
            # when installing, and a Qt outside the system paths would not be found.
            INSTALL_RPATH_USE_LINK_PATH ON)
        if(WIN32)
            # Debug and Release use different C++ runtimes on Windows, so a package
            # installs both, side by side, as Qt does.
            set_target_properties(Sonde${component} PROPERTIES DEBUG_POSTFIX d)
        endif()
    endforeach()
endfunction()

# Installs the libraries, public headers, sonde and sonde-bridge, the agent-loop templates,
# the licenses, and the package files.
function(sonde_install)
    _sonde_libraries(components)
    set(libraries)
    foreach(component IN LISTS components)
        list(APPEND libraries Sonde${component})
        string(TOLOWER ${component} dir)
        # Only the public headers: the private *_p.h ones stay next to the sources.
        install(DIRECTORY "${PROJECT_SOURCE_DIR}/src/${dir}/sonde"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
            FILES_MATCHING PATTERN "*.h")
        install(FILES "${PROJECT_BINARY_DIR}/src/${dir}/sonde/sonde_${dir}_export.h"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/sonde")
    endforeach()
    install(FILES "${PROJECT_BINARY_DIR}/src/core/sonde/version.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/sonde")

    # A static library's compiled-in resources are object libraries of their own (design
    # 0034), which the package has to carry too.
    set(resources)
    foreach(library IN LISTS libraries)
        get_target_property(extra ${library} SONDE_RESOURCE_TARGETS)
        if(extra)
            list(APPEND resources ${extra})
        endif()
    endforeach()
    install(TARGETS ${libraries} ${resources} EXPORT SondeTargets
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        OBJECTS DESTINATION "${CMAKE_INSTALL_LIBDIR}")
    if(TARGET sonde-bridge)
        # Keep the RPATH to Qt's library directory (see above).
        set_target_properties(sonde-bridge PROPERTIES INSTALL_RPATH_USE_LINK_PATH ON)
        install(TARGETS sonde-bridge EXPORT SondeTargets RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    endif()

    # The sonde command (design 0030). The word list it computes instance keys with is built
    # in, as in the libraries, so only its license is installed.
    if(TARGET sonde-cli)
        # The libraries, if they are shared, from bin/; and Qt's library directory (see above).
        file(RELATIVE_PATH libdir "/prefix/${CMAKE_INSTALL_BINDIR}" "/prefix/${CMAKE_INSTALL_LIBDIR}")
        if(APPLE)
            set(rpath "@loader_path/${libdir}")
        else()
            set(rpath "$ORIGIN/${libdir}")
        endif()
        set_target_properties(sonde-cli PROPERTIES INSTALL_RPATH "${rpath}" INSTALL_RPATH_USE_LINK_PATH ON)
        install(TARGETS sonde-cli RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    endif()
    # libsonde-inject and its parts (design 0117), which sonde looks for in the library
    # directory; they keep the RPATH to Qt's, and find each other beside them.
    foreach(target SondeInject SondeInjectWidgets SondeInjectQuick)
        if(TARGET ${target})
            set_target_properties(${target} PROPERTIES INSTALL_RPATH_USE_LINK_PATH ON)
            install(TARGETS ${target} LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}")
        endif()
    endforeach()
    # sonde-viewer, which `sonde view` looks for beside sonde (design 0071).
    if(TARGET sonde-viewer)
        set_target_properties(sonde-viewer PROPERTIES INSTALL_RPATH "${rpath}" INSTALL_RPATH_USE_LINK_PATH ON)
        install(TARGETS sonde-viewer RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    endif()
    # Man pages and shell completions (design 0036), where man, bash-completion and zsh look
    # under the prefix; SONDE_INSTALL_SHELL_FILES=OFF for a packager who places them.
    if(SONDE_INSTALL_SHELL_FILES AND TARGET sonde_shell_files)
        set(share ${PROJECT_BINARY_DIR}/share)
        install(FILES ${share}/man/man1/sonde.1 ${share}/man/man1/sonde-bridge.1
            DESTINATION "${CMAKE_INSTALL_MANDIR}/man1")
        if(TARGET sonde-viewer)
            install(FILES ${share}/man/man1/sonde-viewer.1
                DESTINATION "${CMAKE_INSTALL_MANDIR}/man1")
        endif()
        install(FILES ${share}/bash-completion/completions/sonde
                      ${share}/bash-completion/completions/sonde-bridge
            DESTINATION "${CMAKE_INSTALL_DATADIR}/bash-completion/completions")
        install(FILES ${share}/zsh/site-functions/_sonde
            DESTINATION "${CMAKE_INSTALL_DATADIR}/zsh/site-functions")
    endif()
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/templates/"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/sonde/templates")
    install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION "${CMAKE_INSTALL_DOCDIR}")
    install(FILES "${PROJECT_SOURCE_DIR}/src/core/wordlist/LICENSE"
        DESTINATION "${CMAKE_INSTALL_DOCDIR}" RENAME LICENSE.wordlist)
    # QuickJS, built into sonde for `sonde run` when it was fetched (design 0035).
    if(SONDE_QUICKJS_LICENSE)
        install(FILES "${SONDE_QUICKJS_LICENSE}"
            DESTINATION "${CMAKE_INSTALL_DOCDIR}" RENAME LICENSE.quickjs)
    endif()

    install(EXPORT SondeTargets NAMESPACE Sonde:: DESTINATION "${SONDE_PACKAGE_DIR}")

    # Read by SondeConfig.cmake.in.
    set(SONDE_INSTALLED_COMPONENTS ${components})
    set(SONDE_QT_VERSION ${Qt6_VERSION})
    # Sonde::Embedded carries a static Sonde::Core inside, and Qt with it, so its users need
    # no Qt to build; a shared Sonde::Core is linked beside it, which brings Qt's targets.
    if(BUILD_SHARED_LIBS)
        set(SONDE_EMBEDDED_QT "Core;Network")
    else()
        set(SONDE_EMBEDDED_QT "")
    endif()
    configure_package_config_file(
        "${PROJECT_SOURCE_DIR}/cmake/SondeConfig.cmake.in"
        "${PROJECT_BINARY_DIR}/SondeConfig.cmake"
        INSTALL_DESTINATION "${SONDE_PACKAGE_DIR}")
    # Any 1.x at least as new as the one asked for: an application that finds the package
    # is built against its headers, which every 1.x keeps building (design 0031). The binary
    # interface is kept by the SOVERSION above, major.minor, for programs already built.
    write_basic_package_version_file(
        "${PROJECT_BINARY_DIR}/SondeConfigVersion.cmake"
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMajorVersion)
    install(FILES
        "${PROJECT_BINARY_DIR}/SondeConfig.cmake"
        "${PROJECT_BINARY_DIR}/SondeConfigVersion.cmake"
        DESTINATION "${SONDE_PACKAGE_DIR}")
endfunction()
