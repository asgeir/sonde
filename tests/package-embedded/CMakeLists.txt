# An application with no Qt, built against an installed Sonde::Embedded (design 0068): with
# a static Sonde, it is configured without Qt's CMake package (tests/package_test.py).
cmake_minimum_required(VERSION 3.24)
project(package-embedded LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Sonde ${SONDE_EXPECTED_VERSION} REQUIRED COMPONENTS Embedded)
add_executable(package-embedded main.cpp)
target_link_libraries(package-embedded PRIVATE Sonde::Embedded)
