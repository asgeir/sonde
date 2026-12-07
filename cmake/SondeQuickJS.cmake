# QuickJS (the quickjs-ng fork, MIT), the JavaScript engine of `sonde run` (design 0035).
# Linked into the sonde program only. A copy the system or a package manager installed is
# used if there is one (find_package(qjs)) and it is the pinned release's minor version;
# otherwise the pinned release is fetched. For an offline build, point
# FETCHCONTENT_SOURCE_DIR_QJS at an unpacked copy of that release.
include(FetchContent)

enable_language(C)

# The pinned release; an installed QuickJS must have its major and minor version.
set(SONDE_QUICKJS_VERSION 0.18.0)

FetchContent_Declare(qjs
    URL      https://github.com/quickjs-ng/quickjs/archive/refs/tags/v${SONDE_QUICKJS_VERSION}.tar.gz
    URL_HASH SHA256=28bcd89aa3683fd2a946537e5ce3f11cc46b5cbf3383c7561aaef3df5ff9f1dd
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    FIND_PACKAGE_ARGS NAMES qjs CONFIG)

# A function, so that its settings stay out of Sonde's own scope: a static library inside
# sonde, nothing installed, none of its programs, examples or tests.
function(sonde_add_quickjs)
    set(BUILD_SHARED_LIBS OFF)
    set(QJS_ENABLE_INSTALL OFF)
    set(QJS_BUILD_EXAMPLES OFF)
    set(QJS_BUILD_LIBC OFF)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    FetchContent_MakeAvailable(qjs)
    if(qjs_SOURCE_DIR)
        # Fetched: its programs aren't needed, and it isn't Sonde's code to lint.
        foreach(target qjs_exe qjsc qjs-libc run-test262 api-test)
            if(TARGET ${target})
                set_target_properties(${target} PROPERTIES EXCLUDE_FROM_ALL TRUE)
            endif()
        endforeach()
        set_target_properties(qjs PROPERTIES C_CLANG_TIDY "" CXX_CLANG_TIDY "")
        # Its header as a system header, so Sonde's strict warnings don't apply to it.
        get_target_property(includes qjs INTERFACE_INCLUDE_DIRECTORIES)
        set_target_properties(qjs PROPERTIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${includes}")
        set(SONDE_QUICKJS_LICENSE "${qjs_SOURCE_DIR}/LICENSE" CACHE INTERNAL "")
    else()
        sonde_check_installed_quickjs()
    endif()
endfunction()

# An installed QuickJS must be the release fetched above: its C API changes between minor
# releases. Its package has no version file, so the version comes from quickjs.h.
function(sonde_check_installed_quickjs)
    string(REGEX MATCH "^[0-9]+\\.[0-9]+" wanted "${SONDE_QUICKJS_VERSION}")
    get_target_property(includes qjs INTERFACE_INCLUDE_DIRECTORIES)
    find_file(header quickjs.h PATHS ${includes} NO_DEFAULT_PATH NO_CACHE)
    set(found "an unknown version")
    if(header)
        file(STRINGS "${header}" lines REGEX "^#define QJS_VERSION_(MAJOR|MINOR) ")
        string(REGEX REPLACE ".*MAJOR ([0-9]+).*MINOR ([0-9]+).*" "\\1.\\2" found "${lines}")
    endif()
    if(NOT found STREQUAL wanted)
        message(FATAL_ERROR
            "sonde run needs QuickJS ${wanted} (quickjs-ng), but the one installed is ${found}"
            " (${header}). Build with -DCMAKE_DISABLE_FIND_PACKAGE_qjs=ON to use the pinned"
            " release instead, or with -DSONDE_BUILD_SCRIPTING=OFF to leave sonde run out.")
    endif()
endfunction()
sonde_add_quickjs()
