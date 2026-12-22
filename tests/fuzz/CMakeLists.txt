# libFuzzer targets. Configure with -DSONDE_BUILD_FUZZERS=ON and Clang (see
# tests/fuzz/run.py, which does this in a Debian container).

# Adds a fuzz target linked with libFuzzer.
function(sonde_add_fuzzer name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE Sonde::Core)
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
    target_compile_options(${name} PRIVATE -fsanitize=fuzzer)
    target_link_options(${name} PRIVATE -fsanitize=fuzzer)
endfunction()

sonde_add_fuzzer(fuzz_http_parser fuzz_http_parser.cpp)
sonde_add_fuzzer(fuzz_jsonrpc fuzz_jsonrpc.cpp)
sonde_add_fuzzer(fuzz_json_variant fuzz_json_variant.cpp)
# The unwinder is for Linux on x86_64 and aarch64 only (design 0147).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    sonde_add_fuzzer(fuzz_crash_record fuzz_crash_record.cpp)
endif()
