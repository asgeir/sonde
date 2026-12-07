# A gRPC server in plain C++ with Sonde::Embedded, whose loop's port Sonde wakes through the
# completion queue (<sonde/grpc.h>, design 0068), and a plain gRPC client. Built only with
# SONDE_BUILD_GRPC_EXAMPLE, which needs gRPC; POSIX only (the server waits for its stop
# signal with sigwait()).
if(WIN32)
    return()
endif()

# No Qt here: Sonde::Embedded's headers take no Qt types, and <sonde/grpc.h> is header-only.
add_executable(grpc-server server.cpp)
target_link_libraries(grpc-server PRIVATE Sonde::Embedded gRPC::grpc++)
set_target_properties(grpc-server PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)

add_executable(grpc-client client.cpp)
target_link_libraries(grpc-client PRIVATE gRPC::grpc++)
set_target_properties(grpc-client PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
