# The BIP39 English word list (wordlist/LICENSE), embedded for instanceKey().
# The sonde command links Sonde::Core, so it computes the same keys.
set(_sonde_wordlist ${CMAKE_CURRENT_SOURCE_DIR}/wordlist/bip39-english.txt)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_sonde_wordlist})
file(STRINGS ${_sonde_wordlist} _sonde_words)
list(LENGTH _sonde_words _sonde_word_count)
if(NOT _sonde_word_count EQUAL 2048)
    message(FATAL_ERROR "${_sonde_wordlist}: expected 2048 words, found ${_sonde_word_count}")
endif()
list(JOIN _sonde_words "\",\n    \"" _sonde_word_lines)
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/sonde_wordlist_p.h CONTENT [=[
#pragma once

/// @file sonde_wordlist_p.h
/// @brief Private, generated from src/core/wordlist/bip39-english.txt: the BIP39 English word list.

#include <array>

namespace Sonde {

/// @brief The BIP39 English word list (MIT License; see src/core/wordlist/LICENSE).
inline constexpr std::array<const char *, 2048> kBip39English{
    "@_sonde_word_lines@",
};

} // namespace Sonde
]=] @ONLY)

# sonde/version.h: the version macros (design 0031).
configure_file(sonde/version.h.in ${CMAKE_CURRENT_BINARY_DIR}/sonde/version.h @ONLY)

qt_add_library(SondeCore ${SONDE_LIBRARY_TYPE}
    sonde/global.h
    sonde/expected.h
    sonde/privateptr.h
    sonde/session.h
    ${CMAKE_CURRENT_BINARY_DIR}/sonde/version.h
    global.cpp
    threadcheck_p.h
    threadcheck.cpp
    peer_p.h
    peer.cpp
    sessions.cpp
    sonde/server.h
    sonde/types.h
    sonde/eventsource.h
    sonde/log.h
    sonde/logeventsource.h
    sonde/objecttree.h
    sonde/reproscript.h
    sonde/standin.h
    sonde/introspectiontools.h
    sonde/schema.h
    sonde/stalleventsource.h
    sonde/instance.h
    sonde/threadport.h
    sonde/marks.h
    server_p.h
    extravalues_p.h
    reproscript_p.h
    signalcapture_p.h
    instance_p.h
    ${CMAKE_CURRENT_BINARY_DIR}/sonde_wordlist_p.h
    httpparser_p.h
    httpparser.cpp
    server.cpp
    dispatch.cpp
    modern.cpp
    toolcall.cpp
    types.cpp
    uritemplate_p.h
    uritemplate.cpp
    events.cpp
    eventsource_p.h
    eventsource.cpp
    eventsextension.cpp
    log.cpp
    log_p.h
    logeventsource.cpp
    httptransport.cpp
    localtransport.cpp
    objecttree.cpp
    objectnames_p.h
    objectnames.cpp
    shownactions_p.h
    shownactions.cpp
    standin_p.h
    reproscript.cpp
    standin.cpp
    threadport_p.h
    pngwriter.cpp
    screenshotregion_p.h
    surfacerecording.cpp
    surfacerecording_p.h
    surfacetools.cpp
    tablerows.cpp
    tablerows_p.h
    threadport.cpp
    marks_p.h
    marks.cpp
    marktools.cpp
    objectspec_p.h
    jsvalues_p.h
    valuebudget_p.h
    modelargs.cpp
    modelargs_p.h
    introspectiontools.cpp
    signaltools.cpp
    signaltrace.cpp
    connections_p.h
    connections.cpp
    eventfilters_p.h
    eventfilters.cpp
    keptvalues_p.h
    keptvalues.cpp
    signalspy_p.h
    signalspy.cpp
    trace_p.h
    trace.cpp
    statetools.cpp
    inputchanges_p.h
    freeze_p.h
    freeze.cpp
    staterecord_p.h
    staterecord.cpp
    stalleventsource_p.h
    latecalls_p.h
    maincalls_p.h
    stalleventsource.cpp
    ehframe_p.h
    ehunwind_p.h
    ehunwind.cpp
    stackcapture_p.h
    stackcapture.cpp
    elftable_p.h
    demangle_p.h
    librarymodule_p.h
    elfsymbols_p.h
    elfsymbols.cpp
    eventstack_p.h
    eventstack.cpp
    visibility_p.h
    visibility.cpp
    crashrecord_p.h
    crashrecord.cpp
    crashreport_p.h
    crashunwind_p.h
    stacksampler_p.h
    stacksampler.cpp
    instance.cpp
    trust_p.h
    trust.cpp
)
add_library(Sonde::Core ALIAS SondeCore)

generate_export_header(SondeCore
    BASE_NAME SONDE_CORE
    EXPORT_FILE_NAME ${CMAKE_CURRENT_BINARY_DIR}/sonde/sonde_core_export.h)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(SondeCore PUBLIC SONDE_CORE_STATIC_DEFINE)
endif()

target_include_directories(SondeCore PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

target_link_libraries(SondeCore PUBLIC Qt6::Core Qt6::Network)
# Naming the frames of stack samples (design 0016).
if(WIN32)
    target_link_libraries(SondeCore PRIVATE dbghelp)
elseif(UNIX AND NOT APPLE)
    target_link_libraries(SondeCore PRIVATE ${CMAKE_DL_LIBS})
endif()
