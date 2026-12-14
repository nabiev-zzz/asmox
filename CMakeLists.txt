cmake_minimum_required(VERSION 3.20)

project(asmox_backend
    VERSION 0.1.0
    DESCRIPTION "ASMOX restaurant management backend"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Drogon CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)

add_executable(asmox-api
    src/main.cpp
    src/attendance_rules.cpp
    src/credential_security.cpp
)

target_include_directories(asmox-api PRIVATE include)

target_link_libraries(asmox-api PRIVATE Drogon::Drogon OpenSSL::Crypto)

target_compile_options(asmox-api PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)
