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
    # A directory the release doesn't have: fetched, its CMake project isn't added, and so
    # doesn't probe the compiler for each of its flags (design 0115).
    SOURCE_SUBDIR none
    FIND_PACKAGE_ARGS NAMES qjs CONFIG)

# Fetched, or an installed package if there is one; a fetched release is built by
# sonde_add_quickjs_target().
function(sonde_add_quickjs)
    FetchContent_MakeAvailable(qjs)
    if(qjs_SOURCE_DIR)
        sonde_add_quickjs_target("${qjs_SOURCE_DIR}")
        set(SONDE_QUICKJS_LICENSE "${qjs_SOURCE_DIR}/LICENSE" CACHE INTERNAL "")
    else()
        sonde_check_installed_quickjs()
    endif()
endfunction()

# The QuickJS sources Sonde needs, as a static library inside sonde. The flags are those
# upstream's meson.build gives the library (design 0115): its CMakeLists probes the
# compiler for each instead, about 45 compiles on MSVC. When the pin moves, compare them.
function(sonde_add_quickjs_target dir)
    set(sources dtoa.c libregexp.c libunicode.c quickjs.c)
    # Upstream's own list, read and not run: a new source file stops the build here rather
    # than at link time, or not at all.
    file(READ "${dir}/CMakeLists.txt" upstream)
    string(REGEX MATCH "set\\(qjs_sources([^)]*)\\)" match "${upstream}")
    string(REGEX REPLACE "[ \t\r\n]+" ";" theirs "${CMAKE_MATCH_1}")
    list(REMOVE_ITEM theirs "")
    if(NOT theirs STREQUAL sources)
        message(FATAL_ERROR
            "QuickJS ${SONDE_QUICKJS_VERSION}'s sources are \"${theirs}\", but"
            " cmake/SondeQuickJS.cmake builds \"${sources}\": update its list, and compare"
            " the flags with the release's meson.build (design 0115).")
    endif()
    list(TRANSFORM sources PREPEND "${dir}/")
    add_library(qjs STATIC ${sources})
    set_target_properties(qjs PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS ON
        C_VISIBILITY_PRESET hidden
        C_CLANG_TIDY ""
        CXX_CLANG_TIDY "")
    target_compile_definitions(qjs PRIVATE QUICKJS_NG_BUILD _GNU_SOURCE
        $<$<BOOL:${WIN32}>:WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601>)
    # Not Sonde's code: its warnings are off. char is unsigned, as QuickJS expects.
    if(MSVC)
        # The dash, not a slash: sccache takes a slash option it doesn't know for a second
        # input file, and won't cache the compile (it knows /w and /J). Reported as
        # https://github.com/mozilla/sccache/issues/3126; the slash can come back once an
        # sccache that knows it is the one CI uses.
        target_compile_options(qjs PRIVATE /w /J -experimental:c11atomics)
    else()
        target_compile_options(qjs PRIVATE -w -funsigned-char)
    endif()
    # Its header as a system header, so Sonde's strict warnings don't apply to it.
    target_include_directories(qjs SYSTEM PUBLIC "${dir}")
    find_package(Threads REQUIRED)
    if(NOT WIN32)
        target_link_libraries(qjs PUBLIC m)
    endif()
    target_link_libraries(qjs PUBLIC ${CMAKE_DL_LIBS} Threads::Threads)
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
