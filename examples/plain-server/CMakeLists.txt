# A server in plain C++ with no Qt, which uses Sonde::Embedded, and a Qt client which uses
# Sonde::Core: each marks the commands it handles, for `sonde marks` (design 0068).

# No Qt here: only Sonde::Embedded's headers, which take no Qt types.
add_executable(plain-server server.cpp)
target_link_libraries(plain-server PRIVATE Sonde::Embedded)
set_target_properties(plain-server PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
if(WIN32)
    target_link_libraries(plain-server PRIVATE ws2_32)
endif()

qt_add_executable(plain-client client.cpp)
target_link_libraries(plain-client PRIVATE Sonde::Core Qt6::Network)
set_target_properties(plain-client PROPERTIES MACOSX_BUNDLE OFF)
