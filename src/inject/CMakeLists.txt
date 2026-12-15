# Sonde in an application that doesn't embed it (design 0117): libsonde-inject, which the
# system's loader puts into the process, and a part per toolkit that it loads when the
# process has that toolkit. All three go next to the sonde command, where it finds them.
#
# The parts link libsonde-inject for Sonde::Core and Sonde::Gui, so the process has one copy
# of them, whose integration list both use. With static Sonde libraries, libsonde-inject
# holds them whole and exports them, as Sonde::Embedded does.

function(sonde_inject_output target name)
    set_target_properties(${target} PROPERTIES
        OUTPUT_NAME ${name}
        LIBRARY_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}
        # The parts find libsonde-inject next to them.
        BUILD_RPATH "$<IF:$<PLATFORM_ID:Darwin>,@loader_path,$ORIGIN>"
        INSTALL_RPATH "$<IF:$<PLATFORM_ID:Darwin>,@loader_path,$ORIGIN>")
endfunction()

add_library(SondeInject SHARED inject.cpp)
add_library(Sonde::Inject ALIAS SondeInject)
sonde_inject_output(SondeInject sonde-inject)
target_link_libraries(SondeInject PRIVATE ${CMAKE_DL_LIBS})
if(BUILD_SHARED_LIBS)
    target_link_libraries(SondeInject PRIVATE Sonde::Gui)
else()
    set_target_properties(SondeCore SondeGui PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_link_libraries(SondeInject PRIVATE
        "$<LINK_LIBRARY:WHOLE_ARCHIVE,Sonde::Gui>" "$<LINK_LIBRARY:WHOLE_ARCHIVE,Sonde::Core>")
    # Its headers and definitions, without linking them a second time.
    target_include_directories(SondeInject PRIVATE
        $<TARGET_PROPERTY:SondeGui,INTERFACE_INCLUDE_DIRECTORIES>)
endif()

foreach(part Widgets Quick)
    set(lib Sonde${part})
    string(TOLOWER ${part} lower)
    if(NOT TARGET ${lib})
        continue()
    endif()
    set(target SondeInject${part})
    add_library(${target} SHARED inject${lower}.cpp)
    sonde_inject_output(${target} sonde-inject-${lower})
    if(BUILD_SHARED_LIBS)
        target_link_libraries(${target} PRIVATE ${lib})
    else()
        set_target_properties(${lib} PROPERTIES POSITION_INDEPENDENT_CODE ON)
        # libsonde-inject first: Sonde::Core and Sonde::Gui come from it, not their archives.
        target_link_libraries(${target} PRIVATE SondeInject "$<LINK_LIBRARY:WHOLE_ARCHIVE,${lib}>")
    endif()
endforeach()


# Inline functions and template code hidden, so that the loader can't merge this copy of
# Sonde's with an application's own: on macOS it did, and the application's slots were
# checked against this copy's types (0117's implementation notes).
set_target_properties(SondeInject SondeCore SondeGui PROPERTIES VISIBILITY_INLINES_HIDDEN ON)
foreach(target SondeInjectWidgets SondeInjectQuick SondeWidgets SondeQuick)
    if(TARGET ${target})
        set_target_properties(${target} PROPERTIES VISIBILITY_INLINES_HIDDEN ON)
    endif()
endforeach()
