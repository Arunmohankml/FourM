cmake_minimum_required(VERSION 3.20)
project(FOURM VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX _WINSOCK_DEPRECATED_NO_WARNINGS)
    add_compile_options(/W3 /MP /EHsc)
endif()

option(FOURM_BUILD_SERVER "Build FourMServer (x64)" ON)
option(FOURM_BUILD_LAUNCHER "Build FourMLauncher (x64)" ON)
option(FOURM_BUILD_TESTS "Build automated unit & integration tests" ON)
option(FOURM_BUILD_CLIENT_DLL "Build GTA IV x86 FourMClient.dll / FourM.asi" OFF)

# Lua 5.4.7 static library (MIT)
file(GLOB LUA_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua/*.c")
list(FILTER LUA_SOURCES EXCLUDE REGEX ".*/(lua|luac|onelua|ltests)\\.c$")
add_library(lua54 STATIC ${LUA_SOURCES})
target_include_directories(lua54 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua")

# MinHook (BSD 2-Clause)
add_subdirectory(third_party/minhook)

# Shared protocol & networking library
add_subdirectory(shared)

if(FOURM_BUILD_SERVER)
    add_subdirectory(server)
endif()

if(FOURM_BUILD_LAUNCHER)
    add_subdirectory(client/launcher)
endif()

if(FOURM_BUILD_CLIENT_DLL)
    add_subdirectory(client/game-integration)
endif()

if(FOURM_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
    add_subdirectory(tools/fourm-cli-test)
endif()
