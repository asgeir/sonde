# Developer tooling: coverage instrumentation, clang-tidy and doxygen targets.

# Fuzzing needs Clang's libFuzzer. Everything is built with coverage feedback and the
# address and undefined-behaviour sanitizers; only the fuzz targets link libFuzzer.
if(SONDE_BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        message(FATAL_ERROR "SONDE_BUILD_FUZZERS requires Clang with libFuzzer (not Apple clang)")
    endif()
    add_compile_options(-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined)
    add_link_options(-fsanitize=address,undefined)
endif()

if(SONDE_COVERAGE)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "SONDE_COVERAGE requires Clang (source-based coverage)")
    endif()
    add_compile_options(-fprofile-instr-generate -fcoverage-mapping)
    add_link_options(-fprofile-instr-generate)
endif()

# Finds an LLVM tool, preferring the one matching the compiler on Apple.
function(sonde_find_llvm_tool var name)
    if(APPLE)
        execute_process(COMMAND xcrun -f ${name} OUTPUT_VARIABLE path
                        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    endif()
    if(NOT path)
        find_program(path NAMES ${name} HINTS /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin)
    endif()
    set(${var} "${path}" PARENT_SCOPE)
endfunction()

function(sonde_add_tooling_targets)
    # --- coverage --------------------------------------------------------
    if(SONDE_COVERAGE AND SONDE_BUILD_TESTS)
        sonde_find_llvm_tool(LLVM_COV llvm-cov)
        sonde_find_llvm_tool(LLVM_PROFDATA llvm-profdata)
        get_property(test_binaries GLOBAL PROPERTY SONDE_TEST_BINARIES)
        # Shared builds need the libraries as coverage objects too.
        foreach(lib SondeCore SondeGui SondeWidgets SondeQuick)
            if(TARGET ${lib} AND SONDE_LIBRARY_TYPE STREQUAL "SHARED")
                list(APPEND test_binaries $<TARGET_FILE:${lib}>)
            endif()
        endforeach()
        # ';' would split the shell command; pass a '|'-separated list.
        string(REPLACE ";" "|" binaries_arg "${test_binaries}")
        add_custom_target(coverage
            COMMAND ${CMAKE_COMMAND}
                -DBUILD_DIR=${CMAKE_BINARY_DIR}
                -DSOURCE_DIR=${CMAKE_SOURCE_DIR}
                -DCTEST=${CMAKE_CTEST_COMMAND}
                -DLLVM_COV=${LLVM_COV}
                -DLLVM_PROFDATA=${LLVM_PROFDATA}
                "-DBINARIES=${binaries_arg}"
                -P ${CMAKE_SOURCE_DIR}/cmake/coverage.cmake
            DEPENDS ${test_binaries}
            VERBATIM
            USES_TERMINAL
            COMMENT "Running tests and computing coverage")
    endif()

    # --- clang-tidy ------------------------------------------------------
    find_program(SONDE_RUN_CLANG_TIDY NAMES run-clang-tidy
                 HINTS /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin)
    find_program(SONDE_CLANG_TIDY NAMES clang-tidy
                 HINTS /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin)
    if(SONDE_RUN_CLANG_TIDY AND SONDE_CLANG_TIDY)
        set(extra_args)
        if(APPLE AND CMAKE_OSX_SYSROOT)
            list(APPEND extra_args -extra-arg=-isysroot${CMAKE_OSX_SYSROOT})
        endif()
        # A file whose last check was clean and whose input hasn't changed is skipped
        # (tools/tidy_cache.py); the cache is build/tidy-cache, which CI keeps between runs.
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(SONDE_CLANG_TIDY_CACHE AND Python3_Interpreter_FOUND AND NOT WIN32)
            set(tidy_binary ${PROJECT_SOURCE_DIR}/tools/tidy_cache.py)
            set(tidy_env ${CMAKE_COMMAND} -E env
                SONDE_TIDY_CACHE_CLANG_TIDY=${SONDE_CLANG_TIDY}
                SONDE_TIDY_CACHE_DIR=${CMAKE_BINARY_DIR}/tidy-cache)
        else()
            set(tidy_binary ${SONDE_CLANG_TIDY})
            set(tidy_env)
        endif()
        # Only our own sources; generated (moc, autogen) and third-party code is skipped.
        add_custom_target(clang-tidy
            COMMAND ${tidy_env} ${SONDE_RUN_CLANG_TIDY}
                -clang-tidy-binary ${tidy_binary}
                -p ${CMAKE_BINARY_DIR}
                -quiet
                ${extra_args}
                "^${CMAKE_SOURCE_DIR}/(src|tools|examples|tests)/.*\\.cpp$"
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
            VERBATIM
            USES_TERMINAL
            COMMENT "Running clang-tidy")
    endif()

    # --- doxygen ---------------------------------------------------------
    find_package(Doxygen QUIET)
    if(DOXYGEN_FOUND)
        if(APPLE AND CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL "arm64"
                AND DOXYGEN_VERSION VERSION_EQUAL 1.18.0)
            message(WARNING "Doxygen 1.18.0 (${DOXYGEN_EXECUTABLE}) crashes in most runs on "
                "Apple silicon. Use 1.17.0, as mise.toml does: see docs/guide/developing.md.")
        endif()
        add_custom_target(docs
            COMMAND ${CMAKE_COMMAND} -E env SONDE_DOCS_OUT=${CMAKE_BINARY_DIR}/docs
                ${DOXYGEN_EXECUTABLE} ${CMAKE_SOURCE_DIR}/Doxyfile
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
            VERBATIM
            USES_TERMINAL
            COMMENT "Generating API documentation (warnings are errors)")
    endif()
endfunction()
