add_executable(FourMServer
    src/main.cpp
    src/account.cpp
    src/logger.cpp
    src/config.cpp
    src/http_discovery.cpp
    src/resource_manager.cpp
    src/server.cpp
    fourm_server.rc
)

target_include_directories(FourMServer PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../third_party"
)

target_link_libraries(FourMServer PRIVATE
    fourm_shared
    lua54
    winmm
)

if(MSVC)
    target_compile_options(FourMServer PRIVATE $<$<CONFIG:Release>:/Zi>)
    target_link_options(FourMServer PRIVATE $<$<CONFIG:Release>:/DEBUG:FULL> /OPT:REF /OPT:ICF)
endif()
