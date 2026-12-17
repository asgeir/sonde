# Strict warnings, as errors, for Sonde's own targets.
#
# Applications often build with many warnings as errors, and when they add
# Sonde with FetchContent their flags apply to Sonde's sources as well as its
# headers. Building Sonde itself with a strict set catches those problems here
# first. A consumer's build doesn't get this set (SONDE_STRICT_WARNINGS is off
# when Sonde isn't the top-level project), so a newer compiler's new warning
# can't break it.
#
# To build once without -Werror: cmake --build build --compile-no-warning-as-error
# (or configure with --compile-no-warning-as-error).

include(CheckCXXCompilerFlag)

set(_sonde_warnings
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wnon-virtual-dtor
    -Woverloaded-virtual
    -Wold-style-cast
    -Wcast-align
    -Wconversion
    -Wsign-conversion
    -Wdouble-promotion
    -Wimplicit-fallthrough
    -Wformat=2
    -Wmissing-declarations
    -Wextra-semi
    -Wzero-as-null-pointer-constant
    -Wundef
    -Wdeprecated)

# GCC also has -Wnull-dereference, but its optimizer reports paths inside Qt's own
# headers (QArrayDataPointer, QHash) in Release builds, so only Clang gets it.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    list(APPEND _sonde_warnings -Wcomma -Wunreachable-code -Wnull-dereference)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    list(APPEND _sonde_warnings -Wduplicated-cond -Wduplicated-branches -Wlogical-op)
endif()

# Turned off only for Sonde's programs (examples, tests), so the libraries stay clean:
# - qCInfo(category) << ... passes nothing for the macro's "...", which C++17 -Wpedantic
#   reports. That is Qt's macro, so applications see it in their own code anyway.
# - Code that Qt generates for QML modules, and Q_LOGGING_CATEGORY, define functions
#   without a declaration, which GCC's -Wmissing-declarations reports.
set(_sonde_program_warnings -Wno-missing-declarations)
check_cxx_compiler_flag(-Wvariadic-macro-arguments-omitted _sonde_has_wvmao)
if(_sonde_has_wvmao)
    list(APPEND _sonde_program_warnings -Wno-variadic-macro-arguments-omitted)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    # Before Clang 20 (Debian's 19, in the ThreadSanitizer image) the same warning is
    # part of -Wc++20-extensions, which has no narrower switch.
    list(APPEND _sonde_program_warnings -Wno-c++20-extensions)
endif()
check_cxx_compiler_flag(-Wgnu-zero-variadic-macro-arguments _sonde_has_wgzvma)
if(_sonde_has_wgzvma)
    list(APPEND _sonde_program_warnings -Wno-gnu-zero-variadic-macro-arguments)
endif()

# Collects the targets defined in @p dir and its subdirectories, leaving out
# directories outside the source tree or in a build tree (FetchContent's googletest).
function(_sonde_collect_targets dir out)
    get_property(targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
    get_property(subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    foreach(sub IN LISTS subdirs)
        cmake_path(IS_PREFIX PROJECT_SOURCE_DIR "${sub}" NORMALIZE inside)
        cmake_path(IS_PREFIX PROJECT_BINARY_DIR "${sub}" NORMALIZE in_build)
        if(inside AND NOT in_build)
            _sonde_collect_targets("${sub}" sub_targets)
            list(APPEND targets ${sub_targets})
        endif()
    endforeach()
    set(${out} ${targets} PARENT_SCOPE)
endfunction()

# Applies the warnings to every target Sonde defines. Call it after all add_subdirectory().
function(sonde_apply_warnings)
    if(NOT SONDE_STRICT_WARNINGS)
        return()
    endif()
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        message(STATUS "Sonde: no strict warning set for ${CMAKE_CXX_COMPILER_ID}")
        return()
    endif()
    # clang-cl takes MSVC's options: its -Wall is /Wall, which is -Weverything, and that as
    # errors stops the build in Windows' own headers. It gets MSVC's defaults, as MSVC does.
    if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        message(STATUS "Sonde: no strict warning set for clang-cl")
        return()
    endif()
    _sonde_collect_targets("${PROJECT_SOURCE_DIR}" targets)
    foreach(target IN LISTS targets)
        get_target_property(type ${target} TYPE)
        get_target_property(imported ${target} IMPORTED)
        if(imported OR type STREQUAL "INTERFACE_LIBRARY" OR type STREQUAL "UTILITY")
            continue()
        endif()
        # QuickJS isn't Sonde's code, and it is C: GCC warns about each C++-only option.
        if(target STREQUAL "qjs")
            continue()
        endif()
        target_compile_options(${target} PRIVATE ${_sonde_warnings})
        if(NOT target MATCHES "^Sonde(Core|Gui|Widgets|Quick)$")
            target_compile_options(${target} PRIVATE ${_sonde_program_warnings})
        endif()
        set_target_properties(${target} PROPERTIES COMPILE_WARNING_AS_ERROR ON)
    endforeach()
endfunction()
