# Sonde in code that isn't Qt (design 0068): a shared library with Qt and Sonde::Core
# inside, behind headers with no Qt types.
add_library(SondeEmbedded SHARED
    sonde/embedded.h
    embedded.cpp
)
add_library(Sonde::Embedded ALIAS SondeEmbedded)

generate_export_header(SondeEmbedded
    BASE_NAME SONDE_EMBEDDED
    EXPORT_FILE_NAME ${CMAKE_CURRENT_BINARY_DIR}/sonde/sonde_embedded_export.h)

target_include_directories(SondeEmbedded PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
    # <sonde/marks.h> and <sonde/threadport.h>, which take no Qt types, from Sonde::Core.
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/src/core>
    $<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/src/core>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

if(BUILD_SHARED_LIBS)
    # Sonde::Core is a library of its own: the application links it for marks and ports,
    # but without its usage requirements, which bring Qt's headers.
    target_link_libraries(SondeEmbedded PRIVATE Sonde::Core
                          INTERFACE "$<LINK_ONLY:Sonde::Core>")
else()
    # Sonde::Core is inside, all of it: its marks and ports are this library's to export.
    set_target_properties(SondeCore PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_link_libraries(SondeEmbedded PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,Sonde::Core>")
    target_compile_definitions(SondeEmbedded INTERFACE SONDE_CORE_STATIC_DEFINE)
endif()
