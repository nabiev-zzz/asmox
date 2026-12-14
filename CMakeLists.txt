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
find_path(ARGON2_INCLUDE_DIR argon2.h REQUIRED)
find_library(ARGON2_LIBRARY NAMES argon2 REQUIRED)

add_executable(asmox-api
    src/main.cpp
    src/auth_routes.cpp
    src/manager_routes.cpp
    src/owner_routes.cpp
    src/attendance_routes.cpp
    src/guard_report_routes.cpp
    src/guard_qr_routes.cpp
    src/authentication.cpp
    src/auth_session_rules.cpp
    src/attendance_rules.cpp
    src/credential_security.cpp
)

target_include_directories(asmox-api PRIVATE include ${ARGON2_INCLUDE_DIR})

target_link_libraries(asmox-api PRIVATE Drogon::Drogon OpenSSL::Crypto ${ARGON2_LIBRARY})

target_compile_options(asmox-api PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Werror>
)
